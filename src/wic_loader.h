// Fallback decoding through Windows Imaging Component, for formats Windows has codecs for
// (HEIC/HEIF and AVIF with the Store extensions, JPEG XR, TIFF, ICO, camera RAW...).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "image.h"

namespace htv {

// Extensions worth handing to WIC, lowercase without the dot.
const std::vector<std::string>& wicExtensions();

// Metafiles (EMF, WMF, EMZ, WMZ go to loadMetafile) and the rest to WIC.
LoadResult loadWithWic(const std::filesystem::path& path);

// metafile.cpp: EMF and WMF drawn by GDI+ at any size, like SVG.
const std::vector<std::string>& metafileExtensions();
LoadResult loadMetafile(const std::filesystem::path& path);

}  // namespace htv
