#pragma once

#include "io.h"

namespace pico
{
enum class DialogFormat
{
    raw,
    words,
    xp
};

void extractDialog(const fs::path& input, const fs::path& output, DialogFormat format);
}
