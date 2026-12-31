#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/dmc_resource.h"
#include "dmcresource/image_preview.h"
#include "dmcresource/inspection_document.h"
#include "dmcresource/render_scene.h"
#include "dmcresource/resource_capabilities.h"

namespace dmcresource {

// A picture drawn when it is first looked at, then kept. An archive of
// effects has hundreds of records: drawing them all as it opens took seconds,
// and nobody looks at most of them.
class LazyPicture final {
public:
    explicit LazyPicture(std::function<ImagePreview()> draw) : draw_{std::move(draw)} {}
    // From any thread. Empty when it could not be drawn.
    [[nodiscard]] const ImagePreview& get() const noexcept {
        try {
            std::call_once(once_, [this] {
                try { made_ = draw_(); } catch (...) { made_ = {}; }
                draw_ = nullptr;  // what it was drawn from is no longer needed
            });
        } catch (...) {}
        return made_;
    }

private:
    mutable std::once_flag once_;
    mutable std::function<ImagePreview()> draw_;
    mutable ImagePreview made_;
};

// Generic nested-resource projection used by container/bundle modules.
// Android never needs to know whether the parent is PTX/PAC/PNST/etc.
// A child may expose inspection, a static image, geometry, and more children
// through the same Architecture v2 contracts as a top-level resource.
struct ChildResource {
    std::string id;
    std::string title;
    std::string suggested_filename;
    SourceSpan source_span{};
    ProbeResult probe{};
    ResourceCapabilities capabilities{};
    InspectionDocument inspection;
    RenderScene scene;
    // Primary visual representation used by the normal viewer/gallery.
    ImagePreview image_preview;
    // Optional evidence/diagnostic representation of the same logical child.
    // FXBANK records use this for the EXE-backed Info mode while image_preview
    // remains the Visual/Playback-facing surface.
    ImagePreview info_preview;
    // The two above, not drawn yet (FXBANK records).
    std::shared_ptr<const LazyPicture> lazy_image;
    std::shared_ptr<const LazyPicture> lazy_info;
    // Whether there is a picture, without drawing it, and the picture.
    [[nodiscard]] bool has_picture() const noexcept { return image_preview.available() || lazy_image != nullptr; }
    [[nodiscard]] const ImagePreview& picture() const noexcept {
        return image_preview.available() || lazy_image == nullptr ? image_preview : lazy_image->get();
    }
    std::vector<ChildResource> children;
    // A container's files by slot, as the name list before it in its archive
    // gives them (a cutscene's "m07_b00_CameraSet.txt", "cm_c001.cam", an
    // effect id "G 105"); opening the container names its slots with them.
    std::vector<std::string> member_names;

    // Optional bounded source payload for lazy child materialization. Containers
    // use this only when a child cannot keep a decoded preview resident (for
    // example a PTX slot beyond the gallery RGBA memory budget). The parent
    // retains compressed/encoded bytes; opening/exporting the child routes them
    // back through the canonical decoder rather than inventing a second codec.
    std::vector<std::uint8_t> source_bytes;

    std::string detail;
    std::string trace;
    bool renderable{false};
};

}  // namespace dmcresource
