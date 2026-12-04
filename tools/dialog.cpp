#include "dialog.h"

#include <algorithm>
#include <array>
#include <bit>
#include <sstream>
#include <utility>

namespace pico
{
namespace
{
constexpr std::array labels
{
    std::pair{".Ltitle", std::string_view("PicoClicker")},
    std::pair{".Lstart", std::string_view("Start")}
};

ByteView dialogTemplate(ByteView resource)
{
    // RC writes an empty record before the one numeric dialog resource.
    require(resource.size() >= 64 && u32(resource, 0) == 0 && u32(resource, 4) == 32,
        "Expected the empty header of a Win32 .res file");
    const auto size = u32(resource, 32);
    require(size >= 18 && size % 2 == 0 && u32(resource, 36) == 32 &&
        contains(resource.size(), 64, size) && resource.size() - 64 - size <= 3 &&
        u16(resource, 40) == 0xffff && u16(resource, 42) == 5 && u16(resource, 44) == 0xffff,
        "Expected one dialog with a numeric resource ID");
    return slice(resource, 64, size);
}

template<typename Word>
std::size_t findString(std::span<const Word> stream, std::string_view literal)
{
    // The literal and its terminator are both required to share an ANSI string.
    const auto match = std::ranges::search(stream, std::string_view(literal.data(), literal.size() + 1));
    return static_cast<std::size_t>(match.begin() - stream.begin());
}

std::string encodeDialog(ByteView data, bool xp)
{
    std::vector<std::uint16_t> words;
    for (Offset offset = 0; offset < data.size(); offset += 2)
    {
        words.push_back(u16(data, offset));
    }
    // XP gets its title from the decoded template and only reuses Start as ANSI text.
    const auto sharedLabels = std::span(labels).last(xp ? 1 : labels.size());
    std::vector<bool> terminators(words.size());
    for (const auto& [label, literal] : sharedLabels)
    {
        const auto position = findString(std::span<const std::uint16_t>(words), literal);
        if (position != words.size())
        {
            terminators[position + literal.size()] = true;
        }
    }

    Bytes encoded;
    Bytes tokens;
    std::vector<std::size_t> literals;
    int singleLiteral = -1;
    int inlineItems = -1;
    bool inlineDimensions = false;
    bool mixedLiterals = false;
    std::size_t begin = 0;
    std::size_t end = words.size();
    if (xp)
    {
        // The XP decoder copies a raw prefix before decoding the tokens.
        require(u32(data, 4) == 0, "The compact XP dialog requires a zero extended style");
        begin = 4;
        // One byte supplies the item count when the upper byte and origin can stay zero.
        if (words[4] <= 127 && words[5] == 0 && words[6] == 0)
        {
            inlineItems = words[4];
            begin += 3;
            // Keep short dimensions in the stream. The inline form also handles
            // dimensions that would need full-width escape tokens.
            inlineDimensions = words.size() >= 11 && words[9] == 0 && words[10] == 0 &&
                (words[7] >= 246 || words[8] >= 246);
            if (inlineDimensions)
            {
                begin += 4;
            }
        }
        while (end > begin && !terminators[end - 1] && words[end - 1] == 0)
        {
            --end;
        }
    }
    std::size_t tokenCount = 0;
    for (auto index = begin; index < end; ++index)
    {
        ++tokenCount;
        const auto word = words[index];
        const bool twoZeros = index + 2 < end && words[index + 1] == 0 &&
            words[index + 2] == 0 && !terminators[index + 1] && !terminators[index + 2];
        if (xp && twoZeros && (word == 0x5000 || word == 0x5081 || word == 0x5002 || word == 0x5003))
        {
            // A byte rotation encodes the edit's tab-stop bit alongside the other style bits.
            tokens.push_back(static_cast<std::uint8_t>(247 + std::rotl(static_cast<std::uint8_t>(word), 1)));
            index += 2;
        }
        else if (xp && twoZeros && word == 0)
        {
            // The zero token also terminates the shared ANSI Start string.
            tokens.push_back(0);
            index += 2;
        }
        else if (word == 0 && index + 1 < end && words[index + 1] == 0 &&
            !terminators[index] && !terminators[index + 1])
        {
            tokens.push_back(xp ? 246 : 253);
            ++index;
        }
        else if (word == 0xffff)
        {
            tokens.push_back(255);
        }
        else if (word >= (xp ? 246 : 253) || (xp && word == 0))
        {
            mixedLiterals |= singleLiteral != -1 && singleLiteral != word;
            singleLiteral = word;
            tokens.push_back(254);
            literals.push_back(tokens.size());
            tokens.push_back(static_cast<std::uint8_t>(word));
            tokens.push_back(static_cast<std::uint8_t>(word >> 8));
        }
        else
        {
            tokens.push_back(static_cast<std::uint8_t>(word));
        }
    }
    if (xp && !mixedLiterals)
    {
        // One uncommon word fits in the decoder immediate, saving two bytes per token.
        std::size_t start = 0;
        for (const auto position : literals)
        {
            encoded.insert(encoded.end(), tokens.data() + start, tokens.data() + position);
            start = position + 2;
        }
        encoded.insert(encoded.end(), tokens.begin() + static_cast<std::ptrdiff_t>(start), tokens.end());
    }
    else
    {
        singleLiteral = -1;
        encoded.insert(encoded.end(), tokens.begin(), tokens.end());
    }

    std::ostringstream assembly;
    assembly << ".set .Ldialog_words, " << words.size() << "\r\n"
             << ".set .Ldialog_literal, " << singleLiteral << "\r\n"
             << ".set .Ldecode_count, " << (xp ? tokenCount : end - begin) << "\r\n";
    if (xp)
    {
        assembly << ".set .Ldialog_inline_items, " << (inlineItems >= 0) << "\r\n"
                 << ".set .Ldialog_inline_dimensions, " << inlineDimensions << "\r\n"
                 << ".long " << u32(data, 0) << "\r\n";
        if (inlineItems >= 0)
        {
            assembly << ".byte " << inlineItems << "\r\n";
        }
        if (inlineDimensions)
        {
            assembly << ".long " << u32(data, 14) << "\r\n";
        }
    }
    std::vector<std::pair<std::size_t, std::string_view>> positions;
    std::ostringstream copies;
    for (const auto& [label, literal] : sharedLabels)
    {
        const auto position = findString(ByteView(encoded), literal);
        if (position != encoded.size())
        {
            positions.emplace_back(position, label);
        }
        else
        {
            copies << label << ": .asciz \"" << literal << "\"\r\n";
        }
    }
    std::ranges::sort(positions);
    positions.emplace_back(encoded.size(), "");
    std::size_t offset = 0;
    for (const auto& [position, label] : positions)
    {
        while (offset < position)
        {
            const auto count = (std::min)(std::size_t{16}, position - offset);
            assembly << ".byte " << static_cast<unsigned>(encoded[offset++]);
            for (std::size_t index = 1; index < count; ++index)
            {
                assembly << ", " << static_cast<unsigned>(encoded[offset++]);
            }
            assembly << "\r\n";
        }
        if (!label.empty())
        {
            assembly << label << ":\r\n";
        }
    }
    assembly << copies.str();
    return assembly.str();
}
}

void extractDialog(const fs::path& input, const fs::path& output, DialogFormat format)
{
    const auto resource = readFile(input);
    const auto data = dialogTemplate(resource);
    if (format == DialogFormat::raw)
    {
        writeFile(output, data);
    }
    else
    {
        writeFile(output, encodeDialog(data, format == DialogFormat::xp));
    }
}
}
