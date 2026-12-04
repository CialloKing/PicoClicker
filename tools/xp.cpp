#include "experimental.h"

#include <algorithm>
#include <array>
#include <bit>
#include <functional>
#include <limits>
#include <numeric>
#include <tuple>

namespace pico
{
namespace
{
using NameMask = std::uint32_t;

struct XpImportName
{
    Offset field;
    ByteView spelling;
    bool hint;
};

struct NameSubset
{
    Offset end;
    NameMask last;
};

struct HeaderHole
{
    Offset cursor;
    Offset end;
};

struct NameLayout
{
    Offset pe;
    NameMask code;
    NameMask header;
    NameMask dos;
    NameMask data;
    Offset dataSize;
};

Offset nameStart(Offset end, bool first, bool hint)
{
    // Later hints can reuse the preceding spelling's last two bytes without changing either name.
    return hint ? alignUp(end + (first ? 2 : 0), 2) : end;
}

std::vector<NameSubset> fitNames(std::span<const XpImportName> names, Offset start, Offset limit,
    bool borrowFirstHint = false)
{
    std::vector<NameSubset> fits(NameMask{1} << names.size(), {limit + 1, 0});
    fits.front().end = start;
    // Appending a name is monotonic in the previous end offset, even with alignment.
    // Keeping the shortest arrangement of each subset therefore covers every order.
    for (NameMask subset = 1; subset < fits.size(); ++subset)
    {
        for (auto remaining = subset; remaining; remaining &= remaining - 1)
        {
            const auto index = std::countr_zero(remaining);
            const auto bit = NameMask{1} << index;
            const auto prefix = subset ^ bit;
            const auto& name = names[index];
            const auto end = nameStart(fits[prefix].end, prefix == 0 && !borrowFirstHint, name.hint) +
                name.spelling.size();
            if (end < fits[subset].end)
            {
                fits[subset] = {end, bit};
            }
        }
    }
    return fits;
}

std::optional<std::vector<Offset>> fitXpHeader(std::span<const XpImportName> names,
    std::span<const HeaderHole> holes, NameMask dos)
{
    if (names.size() > 16 || dos == 0)
    {
        return std::nullopt;
    }
    const auto small = holes.first(holes.size() - 1);
    const auto& last = holes.back();
    const auto tail = fitNames(names, last.cursor, last.end, true);
    std::vector<Offset> offsets(names.size());
    std::vector<NameMask> choices(small.size());
    for (std::size_t index = 0; index < small.size(); ++index)
    {
        const auto& hole = small[index];
        for (std::size_t slot = 0; slot < names.size(); ++slot)
        {
            const auto& name = names[slot];
            if (nameStart(hole.cursor, false, name.hint) + name.spelling.size() <= hole.end)
            {
                choices[index] |= NameMask{1} << slot;
            }
        }
    }
    if (!(choices.front() & dos))
    {
        return std::nullopt;
    }
    // Preserve the single-byte final thunk. The small header holes need at most one
    // spelling each for this layout. Cache failed combinations before trying another.
    const auto dosSlot = std::countr_zero(dos);
    offsets[dosSlot] = nameStart(small.front().cursor, false, names[dosSlot].hint);
    std::vector<std::vector<bool>> failed(small.size(), std::vector<bool>(tail.size()));
    const auto assign = [&](auto&& self, std::size_t index, NameMask remaining) -> bool
    {
        if (index == small.size())
        {
            if (tail[remaining].end > last.end)
            {
                return false;
            }
            while (remaining)
            {
                const auto& fit = tail[remaining];
                const auto slot = std::countr_zero(fit.last);
                offsets[slot] = fit.end - names[slot].spelling.size();
                remaining ^= fit.last;
            }
            return true;
        }
        if (failed[index][remaining])
        {
            return false;
        }
        for (auto next = remaining & choices[index]; next; next &= next - 1)
        {
            const auto slot = std::countr_zero(next);
            if (self(self, index + 1, remaining ^ (NameMask{1} << slot)))
            {
                offsets[slot] = nameStart(small[index].cursor, false, names[slot].hint);
                return true;
            }
        }
        if (self(self, index + 1, remaining))
        {
            return true;
        }
        failed[index][remaining] = true;
        return false;
    };
    const auto remaining = static_cast<NameMask>(tail.size() - 1) ^ dos;
    if (!assign(assign, 1, remaining))
    {
        return std::nullopt;
    }
    return offsets;
}

void writeNames(Bytes& image, std::span<const XpImportName> names, std::span<const NameSubset> fits,
    NameMask subset, Offset offset, Offset rva)
{
    while (subset)
    {
        const auto& fit = fits[subset];
        const auto& name = names[std::countr_zero(fit.last)];
        const auto start = fit.end - name.spelling.size();
        copyBytes(image, offset + start, name.spelling, 0, name.spelling.size());
        put32(image, name.field, rva + start - (name.hint ? 2 : 0));
        subset ^= fit.last;
    }
}

std::optional<NameLayout> chooseNameLayout(std::span<const XpImportName> names, Offset headerSize,
    Offset descriptor, std::span<const NameSubset> codeFits, Offset codeLimit,
    std::span<const NameSubset> dataFits, Offset dataLimit, NameMask lastThunk)
{
    constexpr Offset dosSpelling = 4;
    constexpr Offset peWithDosName = 16;
    constexpr Offset peWithoutDosName = 12;
    const auto all = static_cast<NameMask>(codeFits.size() - 1);
    std::vector<NameMask> tails(dataFits.size());
    std::iota(tails.begin(), tails.end(), NameMask{0});
    std::ranges::stable_sort(tails, {}, [&](NameMask mask) { return dataFits[mask].end; });

    std::optional<NameLayout> best;
    for (const auto peOffset : {peWithDosName, peWithoutDosName})
    {
        if (peOffset + headerSize > descriptor)
        {
            continue;
        }
        const auto headerFits = fitNames(names, peOffset + headerSize, descriptor);
        std::vector<NameMask> dosOptions;
        if (peOffset == peWithoutDosName)
        {
            dosOptions.push_back(0);
        }
        else
        {
            for (std::size_t index = 0; index < names.size(); ++index)
            {
                if (names[index].hint && names[index].spelling.size() <= peWithDosName - dosSpelling)
                {
                    dosOptions.push_back(NameMask{1} << index);
                }
            }
            std::ranges::stable_sort(dosOptions, {}, [&](NameMask mask) { return mask != lastThunk; });
        }
        for (const auto tail : tails)
        {
            if (dataFits[tail].end > dataLimit || (tail && best && dataFits[tail].end > best->dataSize))
            {
                break;
            }
            for (const auto dos : dosOptions)
            {
                if (dos & tail)
                {
                    continue;
                }
                // A DOS RVA needs one byte. Other name RVAs need two. The null thunk needs none.
                const auto dataSize = tail ? dataFits[tail].end : dataFits[0].end - (dos == lastThunk ? 7 : 6);
                if (best && dataSize > best->dataSize)
                {
                    continue;
                }
                const auto unplaced = all ^ tail ^ dos;
                // Once the tail and optional DOS name are fixed, every code subset has one header complement.
                for (auto code = unplaced;; code = (code - 1) & unplaced)
                {
                    const auto header = unplaced ^ code;
                    if (codeFits[code].end <= codeLimit && headerFits[header].end <= descriptor &&
                        (!best || std::tuple{dataSize, codeFits[code].end} <
                            std::tuple{best->dataSize, codeFits[best->code].end}))
                    {
                        best = NameLayout{peOffset, code, header, dos, tail, dataSize};
                    }
                    if (!code)
                    {
                        break;
                    }
                }
                if (best && best->dataSize == dataFits[0].end - 7)
                {
                    return best;
                }
            }
        }
    }
    return best;
}

bool moveXpWorkspace(const Pe& pe, const Section& text, const Section& data, Offset firstName,
    Bytes& output, Offset textOffset, Offset workspace, Offset writableEnd, Offset iatEnd)
{
    const auto oldIatEnd = pe.directory(iat).end();
    const auto prefix = data.fileOffset(oldIatEnd);
    const auto gap = firstName - oldIatEnd;
    constexpr Offset recordSize = 12;
    // Older linked images have only alignment padding after the IAT.
    if (gap < recordSize || u32(pe.image, prefix) != 0x53575058) // "XPWS"
    {
        return isPadding(pe.image, prefix, gap);
    }
    const auto storage = gap - recordSize;
    if (!contains(writableEnd, workspace, storage) || workspace < iatEnd ||
        !isPadding(pe.image, prefix + recordSize, storage))
    {
        return false;
    }
    for (const auto field : {prefix + 4, prefix + 8})
    {
        const auto rva = u32(pe.image, field);
        if (rva < text.rva + 2 || rva >= text.end())
        {
            return false;
        }
        const auto operand = text.fileOffset(rva);
        const auto lea = u16(pe.image, operand - 2);
        const auto target = textOffset + (rva - text.rva);
        const auto adjustment = workspace - iatEnd;
        if (lea == 0x7b8d) // LEA EDI,[EBX+disp8]
        {
            const Offset oldDisp = pe.image[operand];
            if (oldDisp < recordSize || oldDisp > 127 || oldDisp - recordSize + adjustment > 127)
            {
                return false;
            }
            output[target] = static_cast<std::uint8_t>(oldDisp - recordSize + adjustment);
        }
        else if (lea == 0xbb8d && contains(text.end(), rva, 4)) // LEA EDI,[EBX+disp32]
        {
            const Offset oldDisp = u32(pe.image, operand);
            constexpr Offset maxDisp = (std::numeric_limits<std::int32_t>::max)();
            if (oldDisp < recordSize || oldDisp > maxDisp || oldDisp - recordSize + adjustment > maxDisp)
            {
                return false;
            }
            put32(output, target, oldDisp - recordSize + adjustment);
        }
        else
        {
            return false;
        }
    }
    return true;
}
}

Offset moveXpImportDescriptors(Bytes& image, const Pe& pe, const Section& text, Section& data)
{
    constexpr auto liveSize = 2 * descriptorSize;
    constexpr auto fullSize = 3 * descriptorSize;
    const auto importDir = pe.directory(imports);
    const auto iatDir = pe.directory(iat);
    if (importDir.rva != data.rva || importDir.size != fullSize ||
        iatDir.rva < data.rva + fullSize || iatDir.size == 0 || iatDir.size % 4 ||
        iatDir.end() > data.end() || !isPadding(image, data.offset + liveSize, descriptorSize) ||
        text.rawSize + data.size >= data.rawSize + text.size)
    {
        return 0;
    }

    // The import and IAT directories are the only ones allowed to point to the moving bytes.
    for (Offset index = 0; index < 13; ++index)
    {
        if (index != imports && index != iat &&
            pe.directory(static_cast<DirectoryIndex>(index)).overlaps(data.rva, data.end()))
        {
            return 0;
        }
    }
    std::vector<Offset> fields;
    for (Offset index = 0; index < liveSize; index += descriptorSize)
    {
        const auto descriptor = data.offset + index;
        if (u64(image, descriptor) || u32(image, descriptor + 8))
        {
            return 0;
        }
        fields.push_back(descriptor + 12);
        fields.push_back(descriptor + 16);
    }
    const auto iatOffset = data.fileOffset(iatDir.rva);
    for (auto field = iatOffset; field < iatOffset + iatDir.size; field += 4)
    {
        fields.push_back(field);
    }
    const auto relocOffset = codeOrHeaderRelocationOffset(pe, text);
    if (!relocOffset)
    {
        return 0;
    }
    const auto blocks = relocationBlocks(image, *relocOffset, pe.directory(relocations).size);
    if (blocks.empty())
    {
        return 0;
    }
    for (const auto& block : blocks)
    {
        for (auto entry = block.entries; entry < block.end; entry += 2)
        {
            const auto fixup = u16(image, entry);
            const auto type = fixup >> 12;
            if (type == 0)
            {
                continue;
            }
            const auto rva = block.page + (fixup & 0xfff);
            if (type != 3 || rva < text.rva || rva + 4 > text.end())
            {
                return 0;
            }
            fields.push_back(text.fileOffset(rva));
        }
    }

    std::vector<std::pair<Offset, Offset>> updates;
    for (const auto field : fields)
    {
        const Offset value = u32(image, field);
        const auto base = field < data.offset ? pe.imageBase() : 0;
        if (value < base || value - base < data.rva || value - base >= data.end())
        {
            continue;
        }
        if (value - base < data.rva + fullSize)
        {
            return 0;
        }
        updates.emplace_back(field, value - fullSize);
    }
    for (const auto& [field, value] : updates)
    {
        put32(image, field, value);
    }
    const auto live = slice(image, data.offset, liveSize);
    const Bytes descriptors(live.begin(), live.end());
    auto length = data.size - fullSize;
    copyBytes(image, data.offset, image, data.offset + fullSize, length);
    // The first zero lookup RVA can double as the final IAT terminator.
    if (iatDir.size >= 4 && length >= 4 && data.rva + length == iatDir.end() - fullSize &&
        u32(image, data.offset + length - 4) == 0)
    {
        length -= 4;
    }
    copyBytes(image, data.offset + length, descriptors, 0, liveSize);
    // The null descriptor and the trailing bytes of its predecessor are zero-filled by the loader.
    auto size = length + liveSize;
    while (size > length && image[static_cast<std::size_t>(data.offset + size - 1)] == 0)
    {
        --size;
    }
    clearBytes(image, data.offset + size, data.rawSize - size);
    put32(image, pe.directoryField(imports), data.rva + length);
    put32(image, pe.directoryField(iat), iatDir.rva - fullSize);
    const auto rawSize = alignUp(size, fileAlignment);
    const auto saved = data.rawSize - rawSize;
    data.size = size;
    data.rawSize = rawSize;
    return saved;
}

std::optional<Bytes> moveXpPeHeader(const Bytes& image, const Pe& pe, const Section& text, const Section& data)
{
    constexpr auto liveSize = 2 * descriptorSize;
    constexpr auto fullSize = 3 * descriptorSize;
    const auto headerEnd = data.header + sectionHeaderSize;
    const Offset dataOffset = u32(image, data.header + 20);
    const auto oldImport = pe.directory(imports);
    const auto oldIat = pe.directory(iat);
    const auto oldReloc = pe.directory(relocations);
    if (pe.plus || u32(image, pe.optional + 32) != pageAlignment || text.rva != pageAlignment ||
        text.header >= data.header || dataOffset + data.size != image.size() ||
        oldIat.rva < data.rva || oldIat.size < 8 || oldIat.size % 4 || oldImport.rva < data.rva ||
        oldReloc.size == 0 || oldReloc.end() > pe.pe || oldImport.size != fullSize)
    {
        return std::nullopt;
    }
    const auto descriptor = dataOffset + (oldImport.rva - data.rva);
    const auto tail = dataOffset + (oldIat.end() - data.rva);
    if (tail != descriptor + 4 || image.size() <= tail || image.size() > descriptor + liveSize ||
        !contains(image.size(), descriptor, 36))
    {
        return std::nullopt;
    }

    // Only three directories may have addresses when the DOS header overlaps the PE header.
    for (Offset index = 0; index < pe.directoryCount; ++index)
    {
        if (index != imports && index != relocations && index != iat && u64(image, pe.directories + 8 * index))
        {
            return std::nullopt;
        }
    }

    std::vector<Offset> fields{descriptor + 12, descriptor + 32};
    for (auto slot = dataOffset + (oldIat.rva - data.rva); slot < tail; slot += 4)
    {
        fields.push_back(slot);
    }
    std::vector<ImportName> names;
    for (const auto field : fields)
    {
        const Offset rva = u32(image, field);
        if (rva == 0 || (rva >= text.rva && rva < text.end()))
        {
            continue;
        }
        const auto start = rva + (field < descriptor ? 2 : 0);
        if (rva < headerEnd || start >= pe.headers)
        {
            return std::nullopt;
        }
        const auto end = stringEnd(image, start, pe.headers);
        if (end == start || end == pe.headers)
        {
            return std::nullopt;
        }
        names.push_back({field, rva, end + 1});
    }
    if (names.empty())
    {
        return std::nullopt;
    }
    std::ranges::stable_sort(names, {}, &ImportName::start);

    // e_lfanew overlaps the informational BaseOfData or BaseOfCode field.
    Offset newPe = 12;
    const auto newDescriptor = pe.headers - liveSize;
    auto first = names.front().start;
    const auto last = std::ranges::max(names, {}, &ImportName::end).end;
    auto nameStart = headerEnd - (pe.pe - newPe) + oldReloc.size;
    if (nameStart >= newDescriptor)
    {
        return std::nullopt;
    }
    std::optional<ImportName> dosName;
    if (nameStart + (first & 1) + last - first > newDescriptor && names.size() > 1)
    {
        const auto& name = names.front();
        const auto next = names[1].start;
        if (name.field < descriptor && name.end - name.start <= 14 &&
            nameStart + 4 + (next & 1) + last - next <= newDescriptor)
        {
            // The DOS prefix can hold one short Hint/Name record at PE offset 16.
            newPe = 16;
            nameStart += 4;
            dosName = name;
            names.erase(names.begin());
            first = next;
        }
    }

    auto split = first;
    auto prefixEnd = first;
    for (const auto& name : names)
    {
        split = name.start;
        if (nameStart + (split & 1) + last - split <= newDescriptor)
        {
            break;
        }
        prefixEnd = (std::max)(prefixEnd, name.end);
    }
    const auto headerTarget = nameStart + (split & 1);
    auto length = tail + prefixEnd - first;
    if (headerTarget + last - split > newDescriptor || length >= image.size())
    {
        return std::nullopt;
    }

    // The header page supplies the null descriptor after the last live descriptor.
    const auto shift = pe.pe - newPe;
    const auto newReloc = nameStart - oldReloc.size;
    Bytes candidate(static_cast<std::size_t>(length));
    copyBytes(candidate, pe.headers, image, pe.headers, tail - pe.headers);
    copyBytes(candidate, newPe, image, pe.pe, headerEnd - pe.pe);
    copyBytes(candidate, newReloc, image, oldReloc.rva, oldReloc.size);
    copyBytes(candidate, newDescriptor, image, descriptor, image.size() - descriptor);
    copyBytes(candidate, headerTarget, image, split, last - split);
    copyBytes(candidate, tail, image, first, prefixEnd - first);
    if (dosName)
    {
        copyBytes(candidate, 4, image, dosName->start + 2, dosName->end - dosName->start - 2);
        put32(candidate, dosName->field, 2);
    }
    for (const auto& name : names)
    {
        const auto field = name.field >= descriptor ? newDescriptor + (name.field - descriptor) : name.field;
        const auto rva = name.start < split ? oldIat.end() + (name.start - first) :
            headerTarget + (name.start - split);
        put32(candidate, field, rva);
    }
    candidate[0] = 0x4d;
    candidate[1] = 0x5a;
    if (length == tail)
    {
        // The virtual extent covers both the high zero bytes of the final name RVA and the null thunk.
        while (length > tail - 8 && candidate[static_cast<std::size_t>(length - 1)] == 0)
        {
            --length;
        }
        candidate.resize(static_cast<std::size_t>(length));
    }
    put32(candidate, 60, newPe);
    put32(candidate, pe.directoryField(imports) - shift, newDescriptor);
    put32(candidate, pe.directoryField(relocations) - shift, newReloc);
    put32(candidate, data.header + 16 - shift, length - dataOffset);
    put32(candidate, pe.optional + 8 - shift, length - dataOffset);
    return candidate;
}

std::optional<Bytes> searchXpImportLayout(const Bytes& image, const Pe& pe, const Section& text,
    const Section& data, std::span<const ImportName> importsToPlace, Offset writableExtent)
{
    constexpr auto liveSize = 2 * descriptorSize;
    constexpr auto descriptorBytes = 3 * descriptorSize;
    constexpr Offset dosHint = 2;
    constexpr Offset dosSpelling = 4;
    const auto iatDir = pe.directory(iat);
    const auto reloc = pe.directory(relocations);
    if (pe.plus || pe.sections.size() != 2 || importsToPlace.empty() || importsToPlace.size() > 16 ||
        u32(image, pe.optional + 32) != pageAlignment || text.rva != pageAlignment ||
        text.rawSize != fileAlignment || text.rawEnd() != data.offset ||
        iatDir.size < 8 || reloc.size == 0 || reloc.end() > pe.headers)
    {
        return std::nullopt;
    }
    const auto end = std::ranges::max(importsToPlace, {}, &ImportName::end).end;
    if (end > data.end() || data.end() - end > 3 || !isPadding(image, data.fileOffset(end), data.end() - end))
    {
        return std::nullopt;
    }
    for (Offset index = 0; index < pe.directoryCount; ++index)
    {
        if (index != imports && index != relocations && index != iat && u64(image, pe.directories + 8 * index))
        {
            return std::nullopt;
        }
    }

    const auto descriptor = pe.headers - liveSize;
    const auto iatOffset = data.fileOffset(iatDir.rva);
    const auto finalThunk = data.fileOffset(iatDir.end()) - 8;
    std::vector<XpImportName> names;
    NameMask last = 0;
    for (const auto& entry : importsToPlace)
    {
        const bool hint = entry.field >= iatOffset;
        const auto prefix = hint ? 2 : 0;
        const auto field = hint ? entry.field - descriptorBytes : descriptor + entry.field - data.offset;
        if (entry.field == finalThunk)
        {
            last = NameMask{1} << names.size();
        }
        names.push_back({field, slice(image, data.fileOffset(entry.start) + prefix, entry.end - entry.start - prefix), hint});
    }
    if (!last)
    {
        return std::nullopt;
    }

    auto table = pe.table;
    auto directories = pe.directoryCount;
    while (dropEmptyDirectory(image, table, directories))
    {
    }
    const auto headerSize = table - pe.pe + 2 * sectionHeaderSize + reloc.size;
    const auto textFits = fitNames(names, text.size, text.rawSize);
    const auto dataFits = fitNames(names, iatDir.end() - data.rva - descriptorBytes, data.rawSize);
    const auto layout = chooseNameLayout(names, headerSize, descriptor, textFits, text.rawSize,
        dataFits, data.rawSize, last);
    if (!layout)
    {
        return std::nullopt;
    }
    const auto [newPe, code, header, dos, tailNames, dataBytes] = *layout;

    Bytes shifted = image;
    const Pe shiftedPe(shifted);
    auto shiftedData = data;
    shiftedData.size = iatDir.end() - data.rva;
    moveXpImportDescriptors(shifted, shiftedPe, text, shiftedData);
    const auto newIat = shiftedPe.directory(iat);
    const auto oldDescriptor = shiftedPe.directory(imports);
    if (newIat.rva != iatDir.rva - descriptorBytes || oldDescriptor.rva + 4 != newIat.end())
    {
        return std::nullopt;
    }
    const auto tail = data.fileOffset(newIat.end());
    Bytes output(static_cast<std::size_t>(data.offset + (std::max)(dataBytes, tail - data.offset)));
    // Use the same mapped header and zero-filled descriptor terminator as the existing XP layout.
    output[0] = 0x4d;
    output[1] = 0x5a;
    copyBytes(output, newPe, shifted, pe.pe, table - pe.pe);
    const auto newTable = newPe + table - pe.pe;
    copyBytes(output, newTable, shifted, pe.table, 2 * sectionHeaderSize);
    const auto newReloc = newPe + headerSize - reloc.size;
    copyBytes(output, newReloc, shifted, reloc.rva, reloc.size);
    copyBytes(output, descriptor, shifted, data.fileOffset(oldDescriptor.rva), liveSize);
    copyBytes(output, text.offset, shifted, text.offset, text.size);
    copyBytes(output, data.offset, shifted, data.offset, tail - data.offset);
    const auto workspace = alignUp((std::max)(data.rva + dataBytes, newIat.end()), 4);
    if (!moveXpWorkspace(pe, text, data, importsToPlace.front().start, output, text.offset,
        workspace, data.rva + writableExtent, newIat.end()))
    {
        return std::nullopt;
    }
    const auto headerFits = fitNames(names, newReloc + reloc.size, descriptor);
    writeNames(output, names, textFits, code, text.offset, text.rva);
    writeNames(output, names, headerFits, header, 0, 0);
    writeNames(output, names, dataFits, tailNames, data.offset, data.rva);
    if (dos)
    {
        const auto& name = names[std::countr_zero(dos)];
        copyBytes(output, dosSpelling, name.spelling, 0, name.spelling.size());
        put32(output, name.field, dosHint);
    }
    // With no name tail, the high bytes of the last thunk and the null thunk stay mapped as zeros.
    output.resize(static_cast<std::size_t>(data.offset + dataBytes));
    const auto shift = pe.pe - newPe;
    put32(output, 60, newPe);
    put16(output, newPe + 20, table - pe.optional);
    put32(output, pe.directories - shift - 4, directories);
    put32(output, pe.directoryField(imports) - shift, descriptor);
    put32(output, pe.directoryField(relocations) - shift, newReloc);
    put32(output, pe.directoryField(iat) - shift, newIat.rva);
    put32(output, newTable + 8, textFits[code].end);
    put32(output, newTable + sectionHeaderSize + 8, writableExtent);
    put32(output, newTable + sectionHeaderSize + 16, dataBytes);
    put32(output, pe.optional - shift + 8, dataBytes);
    return output;
}

std::optional<Bytes> packXpFileSection(const Pe& linked, std::span<const ImportName> names)
{
    // The section carrying initial values is RX. Only its IAT is written by
    // the system loader. The dialog buffer and run state have their own RW page.
    if (linked.plus || linked.sections.size() != 4 || names.empty())
    {
        return std::nullopt;
    }
    const auto& text = linked.sections[0];
    const auto& data = linked.sections[1];
    const auto& bss = linked.sections[2];
    const auto& fixups = linked.sections[3];
    const auto importsDir = linked.directory(imports);
    const auto slots = linked.directory(iat);
    const auto reloc = linked.directory(relocations);
    if (text.rva != pageAlignment || text.flags != 0x60000020 || data.name != ".rdata" ||
        bss.name != ".data" || bss.rawSize || bss.size == 0 || bss.flags != 0xc0000040 ||
        importsDir.rva != data.rva || importsDir.end() > slots.rva ||
        reloc.rva != fixups.rva || reloc.size != fixups.size)
    {
        return std::nullopt;
    }
    // The workspace marker and zeroed storage are checked separately from the names.
    auto covered = names.front().start;
    for (const auto& entry : names)
    {
        if (entry.start > covered && !isPadding(linked.image, data.fileOffset(covered), entry.start - covered))
        {
            return std::nullopt;
        }
        covered = (std::max)(covered, entry.end);
    }
    if (!isPadding(linked.image, data.fileOffset(covered), data.end() - covered))
    {
        return std::nullopt;
    }
    for (Offset i = 0; i < linked.directoryCount; ++i)
    {
        if (i != imports && i != iat && i != relocations && u64(linked.image, linked.directories + 8 * i))
        {
            return std::nullopt;
        }
    }

    constexpr Offset pe = 16;
    constexpr Offset optional = pe + coffSize;
    constexpr Offset directories = optional + 96;
    constexpr Offset count = iat + 1;
    constexpr Offset table = directories + 8 * count;
    constexpr Offset writable = table + sectionHeaderSize;
    constexpr Offset relocStart = writable + sectionHeaderSize;
    constexpr Offset descriptors = fileAlignment - 2 * descriptorSize;
    if (relocStart + reloc.size > descriptors)
    {
        return std::nullopt;
    }
    Bytes out(fileAlignment);
    out[0] = 'M';
    out[1] = 'Z';
    copyBytes(out, pe, linked.image, linked.pe, table - pe);
    put32(out, 60, pe);
    put16(out, pe + 6, 2);
    put16(out, pe + 20, table - optional);
    put32(out, optional + 60, fileAlignment);
    put32(out, directories - 4, count);
    put32(out, directories + 8 * imports, descriptors);
    put32(out, directories + 8 * relocations, relocStart);
    copyBytes(out, table, linked.image, text.header, sectionHeaderSize);
    copyBytes(out, writable, linked.image, bss.header, sectionHeaderSize);
    copyBytes(out, relocStart, linked.image, fixups.offset, reloc.size);
    put32(out, table + 20, fileAlignment);

    const auto bssRva = text.rva + pageAlignment;
    put32(out, table + 8, pageAlignment);
    put32(out, writable + 8, alignUp(bss.size, pageAlignment));
    put32(out, writable + 12, bssRva);
    put32(out, optional + 56, bssRva + alignUp(bss.size, pageAlignment));

    // Image section names, COFF object-file information and the optional
    // header's informational size totals are not used to map PE32 pages.
    // Page-sized virtual extents supply a ninth, zero byte after a section name.
    HeaderHole holes[] = {{4, pe}, {pe + 8, pe + 20}, {optional + 4, optional + 16},
        {table, table + 9}, {table + 24, table + 36},
        {writable, writable + 9}, {writable + 24, writable + 36}, {relocStart + reloc.size, descriptors}};
    const auto instructions = slice(linked.image, text.offset, text.size);
    out.insert(out.end(), instructions.begin(), instructions.end());
    const auto firstSlot = data.fileOffset(slots.rva);

    struct Spelling
    {
        ImportName entry;
        Bytes bytes;
        bool hint;
        Offset rva = 0;
    };
    std::vector<Spelling> spellings;
    for (const auto& name : names)
    {
        const bool hint = name.field >= firstSlot;
        const auto start = name.start + (hint ? 2 : 0);
        const auto spelling = slice(linked.image, data.fileOffset(start), name.end - start);
        Bytes bytes(spelling.begin(), spelling.end());
        // The Windows loader supplies the default .dll extension.
        constexpr std::string_view extension(".dll\0", 5);
        if (!hint && bytes.size() > extension.size() &&
            std::ranges::equal(ByteView(bytes).last(extension.size()), extension))
        {
            bytes.resize(bytes.size() - 4);
            bytes.back() = 0;
        }
        spellings.push_back({name, std::move(bytes), hint});
    }
    std::ranges::stable_sort(spellings, std::greater{}, [](const auto& s) { return s.bytes.size(); });

    constexpr std::string_view statusPair("XPSTBusy\0F1\0", 12);
    constexpr Offset statusTagSize = 4;
    const auto atTail = [&](std::string_view marker) -> std::optional<Offset>
    {
        const auto match = std::ranges::find_end(instructions, marker);
        const auto end = static_cast<Offset>(match.end() - instructions.begin());
        if (!match.empty() && instructions.size() - end <= 3 &&
            isPadding(instructions, end, instructions.size() - end, true))
        {
            return static_cast<Offset>(match.begin() - instructions.begin());
        }
        return std::nullopt;
    };
    auto codeSize = text.size;
    Offset statusRva = 0;
    std::optional<std::vector<Offset>> headerLayout;
    if (const auto status = atTail(statusPair))
    {
        // A spelling can end on the already-zero low byte of the entry RVA or
        // the first byte of the unbound descriptor. No PE field changes value.
        auto jointHoles = std::to_array(holes);
        jointHoles[2].end += out[optional + 16] == 0;
        jointHoles.back().end += out[descriptors] == 0;
        std::vector<XpImportName> items;
        NameMask dos = 0;
        const auto finalThunk = data.fileOffset(slots.end()) - 8;
        for (const auto& spelling : spellings)
        {
            if (spelling.entry.field == finalThunk && items.size() < 16)
            {
                dos = NameMask{1} << items.size();
            }
            items.push_back({spelling.entry.field, spelling.bytes, spelling.hint});
        }
        const auto statusBytes = slice(instructions, *status + statusTagSize, statusPair.size() - statusTagSize);
        items.push_back({0, statusBytes, false});
        if ((headerLayout = fitXpHeader(items, jointHoles, dos)))
        {
            statusRva = headerLayout->back();
            copyBytes(out, statusRva, statusBytes, 0, statusBytes.size());
            codeSize = *status;
            out.resize(static_cast<std::size_t>(fileAlignment + codeSize));
        }
    }

    for (std::size_t index = 0; index < spellings.size(); ++index)
    {
        auto& s = spellings[index];
        if (headerLayout)
        {
            const auto start = (*headerLayout)[index];
            copyBytes(out, start, s.bytes, 0, s.bytes.size());
            s.rva = start - (s.hint ? 2 : 0);
            continue;
        }
        HeaderHole* best = nullptr;
        Offset slack = fileAlignment;
        for (auto& hole : holes)
        {
            const auto start = alignUp(hole.cursor, s.hint ? 2 : 1);
            const auto end = start + s.bytes.size();
            if (end <= hole.end && hole.end - end < slack)
            {
                best = &hole;
                slack = hole.end - end;
            }
        }
        if (best)
        {
            const auto start = alignUp(best->cursor, s.hint ? 2 : 1);
            copyBytes(out, start, s.bytes, 0, s.bytes.size());
            best->cursor = start + s.bytes.size();
            s.rva = start;
        }
        else
        {
            out.resize(static_cast<std::size_t>(alignUp(out.size(), s.hint ? 2 : 1)));
            s.rva = text.rva + out.size() - fileAlignment;
            out.insert(out.end(), s.bytes.begin(), s.bytes.end());
        }
        if (s.hint)
        {
            s.rva -= 2;
        }
    }

    constexpr std::string_view statusTail("XPSTBusy\0", 9);
    constexpr Offset statusSize = statusTail.size() - statusTagSize;
    if (const auto status = atTail(statusTail); status && out.size() == fileAlignment + text.size)
    {
        // Names have priority. Harvest the tail only when they all fit and a hole remains.
        const auto hole = std::ranges::find_if(holes, [](const HeaderHole& candidate)
        {
            return candidate.end - candidate.cursor >= statusSize;
        });
        if (hole != std::end(holes))
        {
            codeSize = *status;
            statusRva = hole->cursor;
            copyBytes(out, statusRva, instructions, codeSize + statusTagSize, statusSize);
            out.resize(static_cast<std::size_t>(fileAlignment + codeSize));
        }
    }

    out.resize(static_cast<std::size_t>(alignUp(out.size(), 4)));
    const auto payloadOffset = out.size();
    const auto payloadRva = text.rva + payloadOffset - fileAlignment;
    const auto prefix = importsDir.end();
    const auto payload = slice(linked.image, data.fileOffset(prefix), slots.end() - prefix);
    out.insert(out.end(), payload.begin(), payload.end());
    if (out.size() - fileAlignment > pageAlignment)
    {
        return std::nullopt;
    }
    for (const auto& s : spellings)
    {
        const auto field = s.hint ? payloadOffset + (s.entry.field - data.fileOffset(prefix)) :
            descriptors + (s.entry.field - data.offset);
        put32(out, field, s.rva);
    }
    for (Offset descriptor = 0; descriptor < 2 * descriptorSize; descriptor += descriptorSize)
    {
        const auto old = u32(linked.image, data.offset + descriptor + 16);
        put32(out, descriptors + descriptor + 16, payloadRva + (old - prefix));
    }
    put32(out, directories + 8 * iat, payloadRva + (slots.rva - prefix));
    if (!moveXpWorkspace(linked, text, data, names.front().start, out, fileAlignment,
        bssRva, bssRva + alignUp(bss.size, pageAlignment), payloadRva + payload.size()))
    {
        return std::nullopt;
    }
    const auto blocks = relocationBlocks(linked.image, fixups.offset, reloc.size);
    if (blocks.empty())
    {
        return std::nullopt;
    }
    bool movedStatus = false;
    for (const auto& block : blocks)
    {
        for (auto entry = block.entries; entry < block.end; entry += 2)
        {
            const auto fixup = u16(linked.image, entry);
            if ((fixup >> 12) == 0)
            {
                continue;
            }
            const auto rva = block.page + (fixup & 0xfff);
            if (fixup >> 12 != 3 || rva < text.rva || rva + 4 > text.rva + codeSize)
            {
                return std::nullopt;
            }
            const auto field = fileAlignment + (rva - text.rva);
            const Offset target = u32(out, field) - linked.imageBase();
            if (target >= bss.rva && target < bss.end())
            {
                put32(out, field, linked.imageBase() + bssRva + (target - bss.rva));
            }
            else if (target >= prefix && target < slots.end())
            {
                put32(out, field, linked.imageBase() + payloadRva + (target - prefix));
            }
            else if (statusRva != 0 && target == text.rva + codeSize + statusTagSize)
            {
                put32(out, field, linked.imageBase() + statusRva);
                movedStatus = true;
            }
            else if (target < text.rva || target >= text.rva + codeSize)
            {
                return std::nullopt;
            }
        }
    }
    if (statusRva != 0 && !movedStatus)
    {
        return std::nullopt;
    }
    while (out.size() > payloadOffset && out.back() == 0)
    {
        out.pop_back();
    }
    put32(out, table + 16, out.size() - fileAlignment);
    return out;
}
}
