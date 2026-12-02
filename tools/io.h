#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace pico
{
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;
using Offset = std::uint64_t;

void require(bool condition, std::string_view message);
std::string utf8(const fs::path& path);
Bytes readFile(const fs::path& path);
void writeFile(const fs::path& path, ByteView bytes);
void writeFile(const fs::path& path, std::string_view text);

bool contains(Offset length, Offset offset, Offset count);
bool isPadding(ByteView bytes, Offset offset, Offset count, bool code = false);
ByteView slice(ByteView bytes, Offset offset, Offset count);
Offset alignUp(Offset value, Offset alignment);
Offset stringEnd(ByteView bytes, Offset start, Offset limit);
std::uint16_t u16(ByteView bytes, Offset offset);
std::uint32_t u32(ByteView bytes, Offset offset);
std::uint64_t u64(ByteView bytes, Offset offset);
void put16(Bytes& bytes, Offset offset, Offset value);
void put32(Bytes& bytes, Offset offset, Offset value);
void copyBytes(Bytes& dst, Offset target, ByteView src, Offset start, Offset count);
void clearBytes(Bytes& bytes, Offset start, Offset count);
}
