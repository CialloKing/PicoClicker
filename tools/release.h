#pragma once

#include "pe.h"

namespace pico
{
enum class Edition
{
    standard,
    lite,
    experimental,
    xpLite,
    xpLegacy
};

struct ReleaseOptions
{
    fs::path root = ".";
    fs::path verificationReport;
    std::string sourceCommit;
    bool experimental = false;
    bool legacy = false;
};

void verifyReleaseImage(const Pe& pe, Edition edition, bool x64, bool lld, const fs::path& mapImage = {});
void packRelease(const ReleaseOptions& options);
}
