#include "pe.h"

#include <algorithm>

namespace pico
{
namespace
{
constexpr std::uint32_t readOnly = 0x40000040;
constexpr std::uint32_t readWrite = 0xc0000040;
constexpr std::uint32_t code = 0x60000020;
constexpr std::uint32_t discardable = 0x42000040;

std::vector<Offset> resourceLeaves(ByteView data, Offset rva)
{
    // LLD emits three directory levels. Only leaf payload RVAs need rewriting.
    if (data.size() < 24)
    {
        return {};
    }
    const auto types = u16(data, 14);
    if (types != 2 && (types != 1 || u32(data, 16) != 24))
    {
        return {};
    }
    std::vector<Offset> nodes{0};
    for (int depth = 0; depth < 3; ++depth)
    {
        const Offset count = depth == 0 ? types : 1;
        std::vector<Offset> children;
        for (const auto node : nodes)
        {
            if (node % 4 || !contains(data.size(), node, 16 + 8 * count) ||
                u16(data, node + 12) != 0 || u16(data, node + 14) != count)
            {
                return {};
            }
            for (Offset index = 0; index < count; ++index)
            {
                const auto entry = node + 16 + 8 * index;
                const auto child = u32(data, entry + 4);
                if (u32(data, entry) > 0xffff || ((child >> 31) != 0) != (depth < 2))
                {
                    return {};
                }
                children.push_back(child & 0x7fffffff);
            }
        }
        nodes = std::move(children);
    }
    if (types == 2 && nodes.front() == nodes.back())
    {
        return {};
    }
    const auto payloadStart = rva + (std::max)(nodes.front(), nodes.back()) + 16;
    for (const auto node : nodes)
    {
        if (node % 4 || !contains(data.size(), node, 16))
        {
            return {};
        }
        const Offset address = u32(data, node);
        const auto size = u32(data, node + 4);
        if (address < payloadStart || address + size > rva + data.size() || size == 0)
        {
            return {};
        }
    }
    return nodes;
}

bool contiguousLayout(const Pe& pe)
{
    auto rawEnd = pe.headers;
    auto virtualEnd = pageAlignment;
    for (const auto& section : pe.sections)
    {
        if (section.rva != virtualEnd || section.size == 0 ||
            u32(pe.image, section.header + 24) || u32(pe.image, section.header + 28))
        {
            return false;
        }
        virtualEnd += alignUp(section.size, pageAlignment);
        if (section.rawSize == 0)
        {
            if (section.offset != 0 || section.name != ".data")
            {
                return false;
            }
        }
        else
        {
            if (section.offset != rawEnd || section.rawSize != alignUp(section.size, fileAlignment))
            {
                return false;
            }
            rawEnd = section.rawEnd();
        }
    }
    return rawEnd == pe.image.size() && u32(pe.image, pe.optional + 56) == virtualEnd;
}
}

std::optional<Bytes> compactPe(ByteView image, bool codePadding, bool grow, bool writable)
{
    const Pe pe(image);
    const auto count = pe.sections.size();
    const auto cert = pe.directory(security);
    const auto debugInfo = pe.directory(debug);
    const bool hasResources = count == 5;
    if (pe.pe != standardPeOffset || (!hasResources && (!grow || count != 4)) ||
        u32(image, pe.pe + 12) || u32(image, pe.pe + 16) || u32(image, pe.optional + 64) ||
        pe.machine != (pe.plus ? 0x8664 : 0x14c) || pe.optionalSize != (pe.plus ? 240u : 224u) ||
        (pe.headers != fileAlignment && pe.headers != 2 * fileAlignment) ||
        u32(image, pe.optional + 32) != pageAlignment || u32(image, pe.optional + 36) != fileAlignment ||
        pe.directoryCount != 16 || cert.rva || cert.size || debugInfo.rva || debugInfo.size)
    {
        return std::nullopt;
    }

    const auto& sections = pe.sections;
    const bool packResources = hasResources && sections[1].name == ".data" && sections[2].name == ".rpack";
    if (sections.front().name != ".text" || sections.back().name != ".reloc" ||
        (hasResources && sections[3].name != ".rsrc") ||
        (!packResources && (sections[1].name != ".rdata" || sections[2].name != ".data")) ||
        !contiguousLayout(pe))
    {
        return std::nullopt;
    }

    const auto& constants = sections[packResources ? 2 : 1];
    const auto& resource = sections[3];
    const auto& reloc = sections.back();
    const auto keptCount = packResources ? 3 : count - 1;
    const auto& removed = sections[keptCount];
    const auto resourceDir = pe.directory(resources);
    const auto relocDir = pe.directory(relocations);
    const Offset initialized = u32(image, pe.optional + 8);
    const auto removedBytes = image.size() - removed.offset;
    if (constants.flags != (writable ? readWrite : readOnly) ||
        (hasResources && resource.flags != readOnly) ||
        (!hasResources && (resourceDir.rva || resourceDir.size)) ||
        reloc.flags != discardable || reloc.rawSize != fileAlignment ||
        initialized < removedBytes || relocDir.rva != reloc.rva || relocDir.size != reloc.size || reloc.size < 8 ||
        removed.header > fileAlignment)
    {
        return std::nullopt;
    }
    for (Offset index = 0; index < pe.directoryCount; ++index)
    {
        if (index != relocations && (!packResources || index != resources))
        {
            const auto entry = pe.directory(static_cast<DirectoryIndex>(index));
            if (entry.rva >= removed.rva || entry.end() > removed.rva)
            {
                return std::nullopt;
            }
        }
    }
    // Every relocation block must still target a page in a retained section.
    const auto blocks = relocationBlocks(image, reloc.offset, reloc.size);
    if (blocks.empty())
    {
        return std::nullopt;
    }
    for (const auto& block : blocks)
    {
        if (block.page < pageAlignment || block.page % pageAlignment || block.page >= removed.rva)
        {
            return std::nullopt;
        }
    }

    const Section* space = &constants;
    auto slot = alignUp(space->size, 4);
    if (codePadding && packResources && slot + reloc.size > space->rawSize)
    {
        const auto& text = sections.front();
        const auto codeSlot = alignUp(text.size, 4);
        if (text.flags == code && codeSlot + reloc.size <= text.rawSize)
        {
            space = &text;
            slot = codeSlot;
        }
    }
    const auto tableEnd = slot + reloc.size;
    // A packed resource image can use the space released by its removed section headers.
    const bool headerRelocations = packResources && tableEnd > space->rawSize &&
        contains(fileAlignment, removed.header, reloc.size);
    Offset growth = 0;
    if (!headerRelocations && tableEnd > space->rawSize)
    {
        if (!grow || (hasResources && !packResources) || tableEnd > removed.rva - constants.rva)
        {
            return std::nullopt;
        }
        growth = alignUp(tableEnd, fileAlignment) - constants.rawSize;
    }
    if (!headerRelocations && !isPadding(image, space->offset + space->size,
        (std::min)(tableEnd, space->rawSize) - space->size, space->name == ".text"))
    {
        return std::nullopt;
    }

    std::vector<Offset> leaves;
    if (packResources)
    {
        if (constants.size < 8 || u32(image, constants.offset) != 0x4f434950 ||
            resourceDir.rva != resource.rva || resourceDir.size != resource.size)
        {
            return std::nullopt;
        }
        const auto capacity = u32(image, constants.offset + 4);
        if (capacity < resource.size || capacity > constants.size || capacity % 8 ||
            !isPadding(image, constants.offset + 8, capacity - 8))
        {
            return std::nullopt;
        }
        leaves = resourceLeaves(slice(image, resource.offset, resource.size), resource.rva);
        if (leaves.empty())
        {
            return std::nullopt;
        }
    }

    // Move only file offsets. The retained sections keep their original RVAs.
    const auto shift = pe.headers - fileAlignment;
    Bytes output(static_cast<std::size_t>(removed.offset - shift + growth));
    copyBytes(output, 0, image, 0, fileAlignment);
    copyBytes(output, fileAlignment, image, pe.headers, removed.offset - pe.headers);
    clearBytes(output, removed.header, fileAlignment - removed.header);
    if (headerRelocations)
    {
        copyBytes(output, removed.header, image, reloc.offset, reloc.size);
        put32(output, pe.directoryField(relocations), removed.header);
    }
    else
    {
        copyBytes(output, space->offset - shift + slot, image, reloc.offset, reloc.size);
        put32(output, space->header + 8, tableEnd);
        put32(output, space->header + 16, space->rawSize + growth);
        put32(output, pe.directoryField(relocations), space->rva + slot);
    }
    put16(output, pe.pe + 6, keptCount);
    put32(output, pe.optional + 8, initialized - removedBytes + growth);
    put32(output, pe.optional + 56, removed.rva);
    put32(output, pe.optional + 60, fileAlignment);
    for (std::size_t index = 0; index < keptCount; ++index)
    {
        if (sections[index].offset != 0)
        {
            put32(output, sections[index].header + 20, sections[index].offset - shift);
        }
    }
    if (packResources)
    {
        // SDK tools also expect the resource tree at the start of a named .rsrc.
        const auto start = constants.offset - shift;
        copyBytes(output, start, image, resource.offset, resource.size);
        for (const auto leaf : leaves)
        {
            const auto payload = u32(image, resource.offset + leaf);
            put32(output, start + leaf, constants.rva + (payload - resource.rva));
        }
        clearBytes(output, constants.header, 8);
        constexpr std::uint8_t sectionName[]{'.', 'r', 's', 'r', 'c'};
        copyBytes(output, constants.header, sectionName, 0, sizeof(sectionName));
        put32(output, pe.directoryField(resources), constants.rva);
    }
    return output;
}
}
