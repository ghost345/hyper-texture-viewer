// EMF and WMF (and their gzip-compressed EMZ and WMZ) drawn by GDI+, which every Windows version carries.
// gdiplus.dll is loaded on the first metafile, so it costs nothing at startup.
#include "wic_loader.h"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <type_traits>

namespace htv {

namespace {

// The few GDI+ flat API entries used here, declared by hand: gdiplus.h needs min and max macros.
struct GdiplusStartupInput {
    UINT32 version = 1;
    void* debugEventCallback = nullptr;
    BOOL suppressBackgroundThread = FALSE;
    BOOL suppressExternalCodecs = TRUE;
};
struct RectF {
    float x, y, width, height;
};
constexpr int kPixelFormat32bppARGB = 0x26200A;
constexpr int kSmoothingModeAntiAlias = 4, kPixelOffsetModeHalf = 4, kTextRenderingHintAntiAliasGridFit = 3,
              kInterpolationModeHighQualityBicubic = 7;

struct Gdiplus {
    bool ok = false;
    int(WINAPI* startup)(ULONG_PTR*, const GdiplusStartupInput*, void*) = nullptr;
    int(WINAPI* createMetafileFromStream)(IStream*, void**) = nullptr;
    int(WINAPI* getImageBounds)(void*, RectF*, int*) = nullptr;
    int(WINAPI* getHorizontalResolution)(void*, float*) = nullptr;
    int(WINAPI* getVerticalResolution)(void*, float*) = nullptr;
    int(WINAPI* createBitmapFromScan0)(INT, INT, INT, INT, BYTE*, void**) = nullptr;
    int(WINAPI* getImageGraphicsContext)(void*, void**) = nullptr;
    int(WINAPI* graphicsClear)(void*, UINT32) = nullptr;
    int(WINAPI* setSmoothingMode)(void*, int) = nullptr;
    int(WINAPI* setPixelOffsetMode)(void*, int) = nullptr;
    int(WINAPI* setTextRenderingHint)(void*, int) = nullptr;
    int(WINAPI* setInterpolationMode)(void*, int) = nullptr;
    int(WINAPI* drawImageRectI)(void*, void*, INT, INT, INT, INT) = nullptr;
    int(WINAPI* deleteGraphics)(void*) = nullptr;
    int(WINAPI* disposeImage)(void*) = nullptr;
};

const Gdiplus& gdiplus() {
    static Gdiplus g;
    static std::once_flag once;
    std::call_once(once, [] {
        HMODULE dll = LoadLibraryExW(L"gdiplus.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) dll = LoadLibraryW(L"gdiplus.dll");  // Windows 7 without KB2533623 lacks the search flag
        if (!dll) return;
        auto get = [&](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
            return fn != nullptr;
        };
        bool all = get(g.startup, "GdiplusStartup") && get(g.createMetafileFromStream, "GdipCreateMetafileFromStream") &&
                   get(g.getImageBounds, "GdipGetImageBounds") &&
                   get(g.getHorizontalResolution, "GdipGetImageHorizontalResolution") &&
                   get(g.getVerticalResolution, "GdipGetImageVerticalResolution") &&
                   get(g.createBitmapFromScan0, "GdipCreateBitmapFromScan0") &&
                   get(g.getImageGraphicsContext, "GdipGetImageGraphicsContext") &&
                   get(g.graphicsClear, "GdipGraphicsClear") && get(g.setSmoothingMode, "GdipSetSmoothingMode") &&
                   get(g.setPixelOffsetMode, "GdipSetPixelOffsetMode") &&
                   get(g.setTextRenderingHint, "GdipSetTextRenderingHint") &&
                   get(g.setInterpolationMode, "GdipSetInterpolationMode") &&
                   get(g.drawImageRectI, "GdipDrawImageRectI") && get(g.deleteGraphics, "GdipDeleteGraphics") &&
                   get(g.disposeImage, "GdipDisposeImage");
        ULONG_PTR token = 0;
        GdiplusStartupInput input;
        g.ok = all && g.startup(&token, &input, nullptr) == 0;  // shut down with the process
    });
    return g;
}

// A GDI+ metafile made from the file's bytes; GDI+ objects are not shared between threads, so each drawing
// makes its own.
struct Metafile {
    void* image = nullptr;
    explicit Metafile(const std::vector<uint8_t>& bytes) {
        IStream* stream = SHCreateMemStream(bytes.data(), UINT(bytes.size()));
        if (!stream) return;
        if (gdiplus().createMetafileFromStream(stream, &image) != 0) image = nullptr;
        stream->Release();
    }
    ~Metafile() {
        if (image) gdiplus().disposeImage(image);
    }
    Metafile(const Metafile&) = delete;
    Metafile& operator=(const Metafile&) = delete;
};

class MetafileSource : public VectorSource {
public:
    explicit MetafileSource(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) { format = GpuFormat::BGRA8Srgb; }

    bool render(float scale, uint32_t width, uint32_t height, Surface& out, std::string& error) const override {
        (void)scale;
        out.width = width;
        out.height = height;
        out.rowPitch = width * 4;
        out.data.assign(size_t(out.rowPitch) * height, 0);
        const Gdiplus& g = gdiplus();
        Metafile file(bytes_);
        void* bitmap = nullptr;
        void* graphics = nullptr;
        if (!file.image ||
            g.createBitmapFromScan0(INT(width), INT(height), INT(out.rowPitch), kPixelFormat32bppARGB, out.data.data(), &bitmap) != 0 ||
            g.getImageGraphicsContext(bitmap, &graphics) != 0) {
            if (bitmap) g.disposeImage(bitmap);
            error = "Windows cannot draw this metafile";
            return false;
        }
        g.graphicsClear(graphics, 0);
        g.setSmoothingMode(graphics, kSmoothingModeAntiAlias);
        g.setPixelOffsetMode(graphics, kPixelOffsetModeHalf);
        g.setTextRenderingHint(graphics, kTextRenderingHintAntiAliasGridFit);
        g.setInterpolationMode(graphics, kInterpolationModeHighQualityBicubic);
        const int status = g.drawImageRectI(graphics, file.image, 0, 0, INT(width), INT(height));
        g.deleteGraphics(graphics);
        g.disposeImage(bitmap);  // the pixels stay in `out`, which the bitmap only borrowed
        if (status != 0) {
            error = "Windows cannot draw this metafile";
            return false;
        }
        return true;
    }

    const std::vector<uint8_t>& bytes() const { return bytes_; }

private:
    std::vector<uint8_t> bytes_;
};

bool readWholeFile(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bool ok = size > 0 && size < 0x7fffffff;
    if (ok) {
        out.resize(size_t(size));
        ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    }
    std::fclose(f);
    return ok;
}

uint32_t readU32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

}  // namespace

const std::vector<std::string>& metafileExtensions() {
    static const std::vector<std::string> list = {"emf", "wmf", "emz", "wmz"};
    return list;
}

LoadResult loadMetafile(const std::filesystem::path& path) {
    LoadResult r;
    std::vector<uint8_t> bytes;
    if (!readWholeFile(path, bytes)) {
        r.error = "the file cannot be read";
        return r;
    }
    bool compressed = false;
    std::vector<uint8_t> unpacked;
    if (bytes.size() >= 2 && bytes[0] == 0x1f && bytes[1] == 0x8b) {
        if (!gunzip(bytes.data(), bytes.size(), unpacked)) {
            r.error = "the compressed metafile is damaged";
            return r;
        }
        bytes.swap(unpacked);
        compressed = true;
    }
    const bool emf = bytes.size() >= 44 && readU32(bytes.data()) == 1 && readU32(bytes.data() + 40) == 0x464D4520;  // " EMF"
    const bool placeable = bytes.size() >= 22 && readU32(bytes.data()) == 0x9AC6CDD7;
    const bool wmf = !emf && !placeable && bytes.size() >= 18 && (bytes[0] == 1 || bytes[0] == 2) && bytes[1] == 0 &&
                     bytes[2] == 9 && bytes[3] == 0;
    if (!emf && !placeable && !wmf) {
        r.error = "not an EMF or WMF metafile";
        return r;
    }
    const std::string what = emf ? (compressed ? "EMZ" : "EMF") : (compressed ? "WMZ" : "WMF");
    if (wmf) {
        // A WMF without the placeable header states no size, which GDI+ needs: Windows turns it into an EMF
        // at the size it would print at.
        HENHMETAFILE converted = SetWinMetaFileBits(UINT(bytes.size()), bytes.data(), nullptr, nullptr);
        const UINT n = converted ? GetEnhMetaFileBits(converted, 0, nullptr) : 0;
        if (n) {
            bytes.resize(n);
            GetEnhMetaFileBits(converted, n, bytes.data());
        }
        if (converted) DeleteEnhMetaFile(converted);
        if (!n) {
            r.error = "Windows cannot read this WMF";
            return r;
        }
    }
    if (!gdiplus().ok) {
        r.error = "GDI+ is unavailable, so metafiles cannot be drawn";
        return r;
    }
    float w = 0, h = 0;
    {
        Metafile file(bytes);
        RectF bounds{};
        int unit = 0;
        float dpiX = 96, dpiY = 96;
        if (!file.image || gdiplus().getImageBounds(file.image, &bounds, &unit) != 0) {
            r.error = "Windows cannot read this metafile";
            return r;
        }
        gdiplus().getHorizontalResolution(file.image, &dpiX);
        gdiplus().getVerticalResolution(file.image, &dpiY);
        // The size it prints at, in pixels at 96 dpi: 100% shows it as large as on paper.
        w = bounds.width * 96.0f / (dpiX > 0 ? dpiX : 96.0f);
        h = bounds.height * 96.0f / (dpiY > 0 ? dpiY : 96.0f);
        // Frames are stored inclusive, so a 320 px picture often measures 319.97: call that 320.
        if (std::fabs(w - std::round(w)) < 0.1f) w = std::round(w);
        if (std::fabs(h - std::round(h)) < 0.1f) h = std::round(h);
    }
    auto source = std::make_shared<MetafileSource>(std::move(bytes));
    if (!setUpVector(r.image, source, w, h, what, r.error)) return r;
    r.ok = true;
    return r;
}

}  // namespace htv
