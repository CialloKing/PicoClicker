#include "experimental.h"

#include <algorithm>

namespace pico
{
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
}
