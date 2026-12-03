#pragma once

#include "pe.h"

namespace pico
{
struct ImportName
{
    Offset field;
    Offset start;
    Offset end;
};

std::optional<Offset> codeOrHeaderRelocationOffset(const Pe& pe, const Section& text);
std::optional<Bytes> packXpFileSection(const Pe& linked, std::span<const ImportName> names);
Offset moveXpImportDescriptors(Bytes& image, const Pe& pe, const Section& text, Section& data);
std::optional<Bytes> moveXpPeHeader(const Bytes& image, const Pe& pe, const Section& text, const Section& data);
std::optional<Bytes> searchXpImportLayout(const Bytes& image, const Pe& pe, const Section& text,
    const Section& data, std::span<const ImportName> names, Offset writableExtent);
}
