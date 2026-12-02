#pragma once

#include "io.h"

#include <optional>
#include <string>

namespace pico
{
constexpr Offset sectionHeaderSize = 40;
constexpr Offset fileAlignment = 512;
constexpr Offset pageAlignment = 4096;
constexpr Offset descriptorSize = 20;
constexpr Offset coffSize = 24;
constexpr Offset standardPeOffset = 64;

enum DirectoryIndex
{
    imports = 1,
    resources = 2,
    exceptions = 3,
    security = 4,
    relocations = 5,
    debug = 6,
    loadConfig = 10,
    iat = 12
};

struct Directory
{
    Offset rva;
    Offset size;

    Offset end() const
    {
        return rva + size;
    }

    bool overlaps(Offset start, Offset limit) const
    {
        return size != 0 && rva < limit && end() > start;
    }
};

struct Section
{
    std::string name;
    Offset header;
    Offset size;
    Offset rva;
    Offset rawSize;
    Offset offset;
    std::uint32_t flags;

    Offset end() const
    {
        return rva + size;
    }

    Offset rawEnd() const
    {
        return offset + rawSize;
    }

    Offset fileOffset(Offset address) const
    {
        return offset + (address - rva);
    }
};

struct MappedBytes
{
    ByteView file;
    Offset size;

    Offset read(Offset offset, Offset width) const;
};

struct Pe
{
    explicit Pe(ByteView image);
    Directory directory(DirectoryIndex index) const;
    Offset directoryField(DirectoryIndex index) const;
    Offset imageBase() const;
    Offset pointerSize() const
    {
        return plus ? 8 : 4;
    }
    Offset pointer(Offset offset) const;
    MappedBytes mappedBytes(Offset rva) const;
    ByteView rvaBytes(Offset rva) const;

    ByteView image;
    Offset pe;
    Offset optional;
    Offset optionalSize;
    Offset table;
    Offset directories;
    Offset directoryCount;
    Offset headers;
    std::uint16_t machine;
    bool plus;
    std::vector<Section> sections;
};

struct RelocationBlock
{
    Offset page;
    Offset entries;
    Offset end;
};

std::vector<RelocationBlock> relocationBlocks(ByteView image, Offset start, Offset size);
bool dropEmptyDirectory(ByteView image, Offset& table, Offset& count);
std::optional<Bytes> compactPe(ByteView image, bool codePadding, bool grow = false, bool writable = false);
Bytes compactExperimentalPe(ByteView image, bool xp);
}
