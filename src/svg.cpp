// SVG and SVGZ through lunasvg: the picture is kept and drawn again at each render size the view asks for.
#include "codecs.h"

#ifdef HTV_HAVE_SVG
#include <lunasvg.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#endif

namespace htv {

#ifdef HTV_HAVE_SVG
namespace {

class SvgSource : public VectorSource {
public:
    explicit SvgSource(std::unique_ptr<lunasvg::Document> document) : document_(std::move(document)) {
        format = GpuFormat::RGBA8Srgb;
    }

    bool render(float scale, uint32_t width, uint32_t height, Surface& out, std::string& error) const override {
        out.width = width;
        out.height = height;
        out.rowPitch = width * 4;
        out.data.assign(size_t(out.rowPitch) * height, 0);
        // lunasvg draws premultiplied BGRA into the surface's own memory, then turns it into straight RGBA there.
        lunasvg::Bitmap bitmap(out.data.data(), int(width), int(height), int(out.rowPitch));
        if (bitmap.isNull()) {
            error = "cannot draw the SVG";
            return false;
        }
        // The picture's own box fills the size asked for: `scale` times its size, rounded to whole pixels.
        (void)scale;
        const float sx = float(width) / width_, sy = float(height) / height_;
        std::lock_guard<std::mutex> lock(mutex_);
        document_->render(bitmap, lunasvg::Matrix::scaled(sx, sy));
        bitmap.convertToRGBA();
        return true;
    }

    float width_ = 0.0f, height_ = 0.0f;

private:
    std::unique_ptr<lunasvg::Document> document_;
    mutable std::mutex mutex_;
};

// Text in the browser: the page has no system fonts, so the interface's own Inter stands in for all of them.
void addBrowserFonts() {
#ifdef __EMSCRIPTEN__
    static std::once_flag once;
    std::call_once(once, [] {
        lunasvg_add_font_face_from_file("Arial", false, false, "/fonts/Inter-Regular.ttf");
        lunasvg_add_font_face_from_file("Arial", true, false, "/fonts/Inter-SemiBold.ttf");
    });
#endif
}

}  // namespace
#endif

LoadResult loadSvg(const uint8_t* data, size_t size) {
    LoadResult r;
#ifndef HTV_HAVE_SVG
    (void)data;
    (void)size;
    r.error = "SVG support is not built in";
    return r;
#else
    std::vector<uint8_t> unpacked;
    std::string what = "SVG";
    if (size >= 2 && data[0] == 0x1f && data[1] == 0x8b) {
        if (!gunzip(data, size, unpacked)) {
            r.error = "the compressed SVG is damaged";
            return r;
        }
        data = unpacked.data();
        size = unpacked.size();
        what = "SVGZ";
    }
    addBrowserFonts();
    std::unique_ptr<lunasvg::Document> document = lunasvg::Document::loadFromData(reinterpret_cast<const char*>(data), size);
    if (!document) {
        r.error = "not a valid SVG";
        return r;
    }
    float w = document->width(), h = document->height();
    if (!(w > 0.0f && h > 0.0f)) {
        // No width, height or viewBox: the drawing's own extent, from the origin.
        const lunasvg::Box box = document->boundingBox();
        w = box.x + box.w;
        h = box.y + box.h;
    }
    if (!(w > 0.0f && h > 0.0f) || !std::isfinite(w) || !std::isfinite(h)) {
        r.error = "the SVG has no size and draws nothing";
        return r;
    }
    auto source = std::make_shared<SvgSource>(std::move(document));
    source->width_ = w;
    source->height_ = h;
    if (!setUpVector(r.image, source, w, h, what, r.error)) return r;
    r.ok = true;
    return r;
#endif
}

}  // namespace htv
