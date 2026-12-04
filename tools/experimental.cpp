#include "experimental.h"

#include <algorithm>
#include <array>
#include <tuple>

namespace pico
{
namespace
{
constexpr Offset dosReserved = 28;
constexpr Offset dosStubStart = 48;
constexpr Offset dosEntryIp = 20;
constexpr Offset dosPePointer = 60;
constexpr std::array<std::uint8_t, 5> dosExitProgram{0xb8, 0x01, 0x4c, 0xcd, 0x21};
constexpr Offset dosExitEndPlacement = dosPePointer - dosExitProgram.size();

bool hasDosReservedSpace(const Pe& pe)
{
    // The compact DOS stub has no relocations and its instructions start at offset 48.
    return u16(pe.image, 6) == 0 && u16(pe.image, 8) == dosStubStart / 16 &&
        isPadding(pe.image, dosReserved, dosStubStart - dosReserved);
}

Offset dosNameLimit(const Pe& pe)
{
    // Only the known, self-contained DOS exit program can move within the stub.
    if (pe.pe == standardPeOffset && u32(pe.image, dosEntryIp) == 0 &&
        std::ranges::equal(slice(pe.image, dosStubStart, dosExitProgram.size()), dosExitProgram) &&
        isPadding(pe.image, dosStubStart + dosExitProgram.size(), dosExitEndPlacement - dosStubStart))
    {
        return dosExitEndPlacement;
    }
    return dosStubStart;
}

std::optional<ImportName> importName(const Pe& pe, Offset field, Offset rva, Offset hintSize,
    const Section& data, Offset iatEnd)
{
    if (rva < iatEnd || rva + hintSize >= data.end())
    {
        return std::nullopt;
    }
    const auto offset = data.fileOffset(rva);
    const auto limit = data.offset + data.size;
    const auto nul = stringEnd(pe.image, offset + hintSize, limit);
    if (nul <= offset + hintSize || nul == limit)
    {
        return std::nullopt;
    }
    return ImportName{field, rva, rva + nul - offset + 1};
}

std::vector<ImportName> importNames(const Pe& pe, const Section& data)
{
    const auto importDir = pe.directory(imports);
    const auto iatDir = pe.directory(iat);
    const auto width = pe.pointerSize();
    if (importDir.size != 3 * descriptorSize || importDir.rva < data.rva ||
        importDir.end() > iatDir.rva || iatDir.size == 0 || iatDir.size % width ||
        iatDir.end() > data.end())
    {
        return {};
    }

    // These two linked descriptors share their IAT with the loader's lookup table.
    const auto begin = data.fileOffset(importDir.rva);
    auto slot = iatDir.rva;
    std::vector<ImportName> names;
    for (Offset dll = 0; dll < 2; ++dll)
    {
        const auto descriptor = begin + descriptorSize * dll;
        if (u64(pe.image, descriptor) || u32(pe.image, descriptor + 8) ||
            u32(pe.image, descriptor + 16) != slot)
        {
            return {};
        }
        const auto dllName = importName(pe, descriptor + 12, u32(pe.image, descriptor + 12), 0, data, iatDir.end());
        if (!dllName)
        {
            return {};
        }
        names.push_back(*dllName);
        for (;;)
        {
            if (slot >= iatDir.end())
            {
                return {};
            }
            const auto field = data.fileOffset(slot);
            const auto rva = pe.pointer(field);
            slot += width;
            if (rva == 0)
            {
                break;
            }
            if (rva > 0x7fffffff)
            {
                return {};
            }
            const auto name = importName(pe, field, rva, 2, data, iatDir.end());
            if (!name)
            {
                return {};
            }
            names.push_back(*name);
        }
    }
    if (slot != iatDir.end() || !isPadding(pe.image, begin + 2 * descriptorSize, descriptorSize))
    {
        return {};
    }
    std::ranges::stable_sort(names, {}, &ImportName::start);
    return names;
}

Offset trimmedSize(const Section& text, const Section& data)
{
    return (std::min)(text.rawSize + data.size, data.rawSize + text.size);
}

struct NameTail
{
    Offset cut;
    Offset size;
    Offset rawSize;
    Offset fileSize;
};

NameTail nameTail(const std::vector<ImportName>& names, std::size_t first, const Section& text,
    const Section& data, Offset textSize)
{
    auto cut = names[first].start;
    for (std::size_t index = 0; index < first; ++index)
    {
        cut = (std::max)(cut, names[index].end);
    }
    const auto size = cut - data.rva;
    const auto rawSize = alignUp(size, fileAlignment);
    return {cut, size, rawSize, (std::min)(text.rawSize + size, rawSize + textSize)};
}

bool canRemoveNameTail(const Pe& pe, const std::vector<ImportName>& names, std::size_t first,
    Offset cut, Offset limit, Offset directoryEnd, const Section& text, const Section& data)
{
    auto covered = names[first].start;
    for (std::size_t index = first; index < names.size(); ++index)
    {
        const auto& name = names[index];
        if (name.start > covered && !isPadding(pe.image, data.fileOffset(covered), name.start - covered))
        {
            return false;
        }
        covered = (std::max)(covered, name.end);
    }
    for (auto field = pe.directories; field < directoryEnd; field += 8)
    {
        const Directory entry{u32(pe.image, field), u32(pe.image, field + 4)};
        if (entry.overlaps(cut, limit))
        {
            return false;
        }
    }
    const auto offset = codeOrHeaderRelocationOffset(pe, text);
    if (!offset)
    {
        return false;
    }
    const auto blocks = relocationBlocks(pe.image, *offset, pe.directory(relocations).size);
    if (blocks.empty())
    {
        return false;
    }
    for (const auto& block : blocks)
    {
        for (auto entry = block.entries; entry < block.end; entry += 2)
        {
            const auto fixup = u16(pe.image, entry);
            const auto rva = block.page + (fixup & 0xfff);
            const auto width = pe.pointerSize();
            if ((fixup >> 12) && rva + width > cut && rva < limit)
            {
                return false;
            }
            // A code reference into the names cannot follow a new name packing automatically.
            if ((fixup >> 12) == (pe.plus ? 10 : 3) && rva >= text.rva && rva + width <= text.end())
            {
                const auto value = pe.pointer(text.fileOffset(rva));
                const auto base = pe.imageBase();
                if (value >= base && value - base >= cut && value - base < limit)
                {
                    return false;
                }
            }
        }
    }
    return true;
}

void writeNameBatch(Bytes& image, const Section& data, std::span<const ImportName> names,
    Offset end, Offset offset, Offset rva, Offset sharedHint)
{
    const auto start = names.front().start;
    copyBytes(image, offset, image, data.fileOffset(start + sharedHint), end - start - sharedHint);
    for (const auto& name : names)
    {
        put32(image, name.field, rva - sharedHint + name.start - start);
    }
}

Offset moveImportNameTail(Bytes& image, Pe& pe, Section& data, bool modern)
{
    const auto reloc = pe.directory(relocations);
    auto& text = pe.sections.front();
    const auto headerEnd = pe.sections.back().header + sectionHeaderSize;
    auto headerUsed = headerEnd;
    if (reloc.size == 0 || !codeOrHeaderRelocationOffset(pe, text))
    {
        return 0;
    }
    if (reloc.rva == headerEnd)
    {
        headerUsed += reloc.size;
    }
    else if (reloc.rva < pe.headers && reloc.end() > pe.pe)
    {
        return 0;
    }
    const auto names = importNames(pe, data);
    if (names.size() < 2 || headerUsed >= pe.headers || !isPadding(image, headerUsed, pe.headers - headerUsed))
    {
        return 0;
    }
    const auto end = std::ranges::max(names, {}, &ImportName::end).end;
    const auto limit = data.end();
    if (end > limit || limit - end > 3 || !isPadding(image, data.fileOffset(end), limit - end))
    {
        return 0;
    }

    auto minimumTable = pe.table;
    auto minimumDirectories = pe.directoryCount;
    while (dropEmptyDirectory(image, minimumTable, minimumDirectories))
    {
    }
    const auto capacity = pe.headers - headerUsed + pe.table - minimumTable;
    const auto firstSlot = data.fileOffset(pe.directory(iat).rva);
    const auto sharedHint = [firstSlot, modern](const ImportName& name) -> Offset
    {
        // Function names can use the preceding mapped bytes as their hint.
        // Windows still checks the spelling. DLL names have no hint.
        return modern && name.field >= firstSlot ? 2 : 0;
    };
    const auto batchSize = [&sharedHint](const ImportName& firstName, Offset batchEnd)
    {
        return batchEnd - firstName.start - sharedHint(firstName);
    };
    auto first = names.size();
    // Preserve Hint/Name alignment and any preceding shared terminator.
    while (first > 1 && batchSize(names[first - 1], end) + (names[first - 1].start & 1) <= capacity)
    {
        --first;
    }
    if (first == names.size())
    {
        return 0;
    }
    auto dosFirst = first;
    Offset dosEnd = 0;
    if (modern && hasDosReservedSpace(pe))
    {
        // Reserve the DOS space before scoring the remaining batches against code padding.
        const auto dosLimit = dosNameLimit(pe);
        while (dosFirst > 0)
        {
            const auto& name = names[dosFirst - 1];
            const auto candidateEnd = (std::max)(dosEnd, name.end);
            if (dosReserved + (name.start & 1) + batchSize(name, candidateEnd) > dosLimit)
            {
                break;
            }
            dosEnd = candidateEnd;
            --dosFirst;
        }
    }
    auto layout = nameTail(names, dosFirst, text, data, text.size);

    // Code padding can hold names that did not fit in the header batch.
    auto codeFirst = dosFirst;
    Offset candidateEnd = 0;
    Offset codeEnd = 0;
    Offset codeOffset = 0;
    Offset codeHint = 0;
    for (auto index = dosFirst; index > 0;)
    {
        --index;
        const auto candidateStart = names[index].start;
        candidateEnd = (std::max)(candidateEnd, names[index].end);
        const auto candidateOffset = text.size + ((candidateStart ^ text.size) & 1);
        const auto candidateHint = candidateOffset >= 2 ? sharedHint(names[index]) : 0;
        const auto candidateSize = candidateOffset + candidateEnd - candidateStart - candidateHint;
        if (candidateSize > text.rawSize)
        {
            break;
        }
        const auto candidate = nameTail(names, index, text, data, candidateSize);
        if (candidate.fileSize < layout.fileSize)
        {
            layout = candidate;
            codeFirst = index;
            codeEnd = candidateEnd;
            codeOffset = candidateOffset;
            codeHint = candidateHint;
        }
    }
    if (layout.fileSize >= trimmedSize(text, data) ||
        !canRemoveNameTail(pe, names, codeFirst, layout.cut, limit, minimumTable, text, data))
    {
        return 0;
    }

    const auto start = names[first].start;
    const auto headerHint = sharedHint(names[first]);
    auto target = headerUsed + (start & 1);
    Offset shift = 0;
    while (target + batchSize(names[first], end) > pe.headers)
    {
        target -= 8;
        shift += 8;
    }
    if (shift != 0)
    {
        copyBytes(image, pe.table - shift, image, pe.table, headerUsed - pe.table);
        clearBytes(image, headerUsed - shift, pe.headers - headerUsed + shift);
        for (auto& section : pe.sections)
        {
            section.header -= shift;
        }
        pe.table -= shift;
        pe.optionalSize -= shift;
        pe.directoryCount -= shift / 8;
        put16(image, pe.pe + 20, pe.optionalSize);
        put32(image, pe.directories - 4, pe.directoryCount);
        if (reloc.rva == headerEnd)
        {
            put32(image, pe.directoryField(relocations), reloc.rva - shift);
        }
    }
    const std::span<const ImportName> batches(names);
    writeNameBatch(image, data, batches.subspan(first), end, target, target, headerHint);
    if (dosFirst < first)
    {
        const auto dosOffset = dosReserved + (names[dosFirst].start & 1);
        const auto dosHint = sharedHint(names[dosFirst]);
        if (dosOffset + batchSize(names[dosFirst], dosEnd) > dosStubStart)
        {
            // Keep the DOS CS and PE pointer intact; only the DOS IP follows the code.
            copyBytes(image, dosExitEndPlacement, dosExitProgram, 0, dosExitProgram.size());
            clearBytes(image, dosStubStart, dosExitEndPlacement - dosStubStart);
            put16(image, dosEntryIp, dosExitEndPlacement - dosStubStart);
        }
        writeNameBatch(image, data, batches.subspan(dosFirst, first - dosFirst), dosEnd, dosOffset, dosOffset, dosHint);
    }
    if (codeFirst < dosFirst)
    {
        const auto codeStart = names[codeFirst].start;
        writeNameBatch(image, data, batches.subspan(codeFirst, dosFirst - codeFirst), codeEnd,
            text.offset + codeOffset, text.rva + codeOffset, codeHint);
        text.size = codeOffset + codeEnd - codeStart - codeHint;
    }
    clearBytes(image, data.fileOffset(layout.cut), data.rawSize - layout.size);
    const auto saved = data.rawSize - layout.rawSize;
    data.size = layout.size;
    data.rawSize = layout.rawSize;
    return saved;
}

enum class Placement
{
    keep,
    code,
    dos,
    headers
};

struct RelocationPlan
{
    std::vector<Placement> options{Placement::keep};
    Offset table = 0;
    Offset directoryCount = 0;
};

RelocationPlan planRelocations(const Pe& pe, const Section& text, const Section& data, bool xp)
{
    RelocationPlan plan;
    const auto reloc = pe.directory(relocations);
    if (reloc.size == 0 || reloc.rva <= data.rva || reloc.end() != data.end())
    {
        return plan;
    }
    if (alignUp(text.size, 4) + reloc.size <= text.rawSize)
    {
        plan.options.push_back(Placement::code);
    }
    // The XP stub's reserved words are separate from DOS relocations and code.
    if (xp && reloc.size <= dosStubStart - dosReserved && hasDosReservedSpace(pe))
    {
        plan.options.push_back(Placement::dos);
    }

    plan.table = pe.table;
    plan.directoryCount = pe.directoryCount;
    const auto tableSize = pe.sections.size() * sectionHeaderSize;
    // Empty entries after the IAT can make room for a header placement.
    while (plan.table + tableSize + reloc.size > pe.headers &&
        dropEmptyDirectory(pe.image, plan.table, plan.directoryCount))
    {
    }
    if (plan.table + tableSize + reloc.size <= pe.headers)
    {
        plan.options.push_back(Placement::headers);
    }
    if (plan.options.size() > 1)
    {
        for (Offset index = 0; index < pe.directoryCount; ++index)
        {
            if (index != relocations)
            {
                require(!pe.directory(static_cast<DirectoryIndex>(index)).overlaps(reloc.rva, reloc.end()),
                    "Another data directory overlaps the base relocation table");
            }
        }
    }
    return plan;
}

Offset moveRelocations(Bytes& image, Pe& pe, Section& data, Placement placement, const RelocationPlan& plan)
{
    const auto reloc = pe.directory(relocations);
    const auto source = data.fileOffset(reloc.rva);
    Offset destination;
    Offset rva;
    if (placement == Placement::headers)
    {
        const auto sectionBytes = pe.sections.size() * sectionHeaderSize;
        const auto headerEnd = plan.table + sectionBytes;
        copyBytes(image, plan.table, image, pe.table, sectionBytes);
        clearBytes(image, headerEnd, pe.headers - headerEnd);
        for (auto& section : pe.sections)
        {
            section.header -= pe.table - plan.table;
        }
        pe.table = plan.table;
        pe.optionalSize = plan.table - pe.optional;
        pe.directoryCount = plan.directoryCount;
        put16(image, pe.pe + 20, pe.optionalSize);
        put32(image, pe.directories - 4, pe.directoryCount);
        destination = rva = headerEnd;
    }
    else if (placement == Placement::dos)
    {
        destination = rva = dosReserved;
    }
    else
    {
        auto& text = pe.sections.front();
        const auto slot = alignUp(text.size, 4);
        destination = text.offset + slot;
        rva = text.rva + slot;
        text.size = slot + reloc.size;
    }
    copyBytes(image, destination, image, source, reloc.size);
    clearBytes(image, source, data.rawEnd() - source);
    put32(image, pe.directoryField(relocations), rva);
    data.size = reloc.rva - data.rva;
    const auto rawSize = alignUp(data.size, fileAlignment);
    const auto saved = data.rawSize - rawSize;
    data.rawSize = rawSize;
    return saved;
}

Bytes trimPadding(const Bytes& image, const Pe& pe, const Section& text, const Section& data,
    Offset initialized, Offset writableExtent)
{
    // Only the final section may end between file-alignment boundaries.
    const auto order = [](const Section& section)
    {
        return std::pair{section.rawSize - section.size, section.offset};
    };
    const bool textFirst = order(text) < order(data);
    const auto& first = textFirst ? text : data;
    const auto& last = textFirst ? data : text;
    const auto padding = last.rawSize - last.size;
    const auto lastOffset = pe.headers + first.rawSize;
    Bytes output(static_cast<std::size_t>(lastOffset + last.size));
    copyBytes(output, 0, image, 0, pe.headers);
    copyBytes(output, pe.headers, image, first.offset, first.rawSize);
    copyBytes(output, lastOffset, image, last.offset, last.size);
    put32(output, first.header + 20, pe.headers);
    put32(output, last.header + 20, lastOffset);
    put32(output, first.header + 16, first.rawSize);
    put32(output, last.header + 16, last.size);
    put32(output, text.header + 8, text.size);
    put32(output, data.header + 8, (std::max)(data.size, writableExtent));
    if (textFirst)
    {
        initialized -= padding;
    }
    else
    {
        put32(output, pe.optional + 4, text.rawSize - padding);
    }
    put32(output, pe.optional + 8, initialized);
    if (writableExtent != 0 && textFirst && data.name == ".rdata")
    {
        if (auto xp = moveXpPeHeader(output, pe, text, data))
        {
            return std::move(*xp);
        }
    }
    return output;
}

Offset mergeXpData(Bytes& image, const Pe& pe, const Section& data, const Section& uninitialized)
{
    constexpr std::uint32_t readWrite = 0xc0000040;
    if (pe.plus || data.name != ".rdata" || uninitialized.header <= data.header ||
        uninitialized.size == 0 || uninitialized.offset != 0 ||
        data.flags != readWrite || uninitialized.flags != readWrite ||
        uninitialized.rva != data.rva + alignUp(data.size, pageAlignment))
    {
        return 0;
    }
    // One RW mapping can zero-fill the old .data pages without moving their RVAs.
    clearBytes(image, uninitialized.header, sectionHeaderSize);
    put16(image, pe.pe + 6, pe.sections.size() - 1);
    return uninitialized.end() - data.rva;
}
}

std::optional<Offset> codeOrHeaderRelocationOffset(const Pe& pe, const Section& text)
{
    const auto reloc = pe.directory(relocations);
    if (reloc.rva < pe.headers && reloc.end() <= pe.headers)
    {
        return reloc.rva;
    }
    if (reloc.rva >= text.rva && reloc.end() <= text.end())
    {
        return text.fileOffset(reloc.rva);
    }
    return std::nullopt;
}

Bytes compactExperimentalPe(ByteView input, bool xp)
{
    auto compact = compactPe(input, false, true, xp);
    require(compact.has_value(), "Expected a linked experimental PE that can be compacted");
    const Pe linked(*compact);
    require(linked.sections.size() == 3 && linked.pe == standardPeOffset &&
        linked.headers == fileAlignment && linked.directoryCount == 16 &&
        u32(*compact, linked.optional + 36) == fileAlignment,
        "Expected a compact three-section experimental PE");
    const auto& text = linked.sections.front();
    const auto& middle = linked.sections[1];
    const auto& last = linked.sections.back();
    const bool resourcePacked = middle.name == ".data" && last.name == ".rsrc";
    require(text.name == ".text" && (resourcePacked || (middle.name == ".rdata" && last.name == ".data")),
        "Unexpected sections in the compact experimental PE");
    const std::size_t dataIndex = resourcePacked ? 2 : 1;
    const auto& data = linked.sections[dataIndex];
    const auto& bss = resourcePacked ? middle : last;
    require(bss.rawSize == 0 && text.size != 0 && text.size <= text.rawSize &&
        data.size != 0 && data.size <= data.rawSize && text.offset == linked.headers &&
        data.offset == text.rawEnd() && data.rawEnd() == compact->size(),
        "Unexpected on-disk layout in the compact experimental PE");

    const auto iatRva = linked.directory(iat).rva;
    require(iatRva >= data.rva && iatRva < data.end(), "Missing the experimental IAT");
    if (!xp)
    {
        const auto config = linked.directory(loadConfig);
        const Offset cookie = config.rva + (linked.plus ? 88 : 60);
        const auto width = linked.pointerSize();
        require(config.rva >= data.rva && cookie + width <= data.end() && iatRva >= data.rva + width &&
            linked.pointer(data.fileOffset(cookie)) == linked.imageBase() + (iatRva - width),
            "Expected the experimental stack cookie immediately before the IAT");
    }
    const auto writableExtent = xp ? mergeXpData(*compact, linked, data, bss) : 0;
    const Pe original(*compact);
    const auto plan = planRelocations(original, original.sections.front(), original.sections[dataIndex],
        writableExtent != 0);

    // The XP header move can save bytes after section trimming, so compare finished images.
    Bytes best;
    std::optional<Bytes> searched;
    for (const auto placement : plan.options)
    {
        Bytes image = *compact;
        Pe candidate(image);
        auto& candidateText = candidate.sections.front();
        auto& candidateData = candidate.sections[dataIndex];
        Offset initialized = u32(image, candidate.optional + 8);
        if (placement != Placement::keep)
        {
            initialized -= moveRelocations(image, candidate, candidateData, placement, plan);
        }
        if (writableExtent != 0 && placement == Placement::headers)
        {
            const auto names = importNames(candidate, candidateData);
            const auto cut = candidate.directory(iat).end();
            if (!names.empty() && names.front().start >= cut &&
                canRemoveNameTail(candidate, names, 0, cut, candidateData.end(),
                    candidate.directories + 8 * candidate.directoryCount, candidateText, candidateData))
            {
                searched = searchXpImportLayout(image, candidate, candidateText, candidateData, names, writableExtent);
            }
        }
        if (candidateData.name == ".rdata")
        {
            initialized -= moveImportNameTail(image, candidate, candidateData, !xp);
        }
        if (writableExtent != 0 && placement != Placement::keep)
        {
            initialized -= moveXpImportDescriptors(image, candidate, candidateText, candidateData);
        }
        auto packed = trimPadding(image, candidate, candidateText, candidateData, initialized, writableExtent);
        if (best.empty() || packed.size() < best.size())
        {
            best = std::move(packed);
        }
    }
    // Retain the established layout on ties, including its import hints and addresses.
    if (searched && searched->size() < best.size())
    {
        best = std::move(*searched);
    }
    if (xp)
    {
        const Pe source(input);
        if (auto packed = packXpFileSection(source, importNames(source, source.sections[1]));
            packed && packed->size() < best.size())
        {
            best = std::move(*packed);
        }
    }
    return best;
}
}
