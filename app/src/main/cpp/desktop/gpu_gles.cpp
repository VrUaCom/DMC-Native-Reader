#include "gpu_gles.h"

#include <cstdlib>
#include <string>
#include <string_view>

#include "android/gles_view_backend.h"
#include "dmcresource/view_gpu.h"

namespace dmc_desktop {

bool install_gpu() {
    const char* wish = std::getenv("DMC_READER_GPU");
    const std::string_view wanted = wish != nullptr ? wish : "";
    if (wanted == "0") return false;
    dmcviewer::install_gles_view_backend();
    auto* backend = dmcresource::gpu_view_backend();
    const std::string chip = backend != nullptr ? backend->describe() : std::string{};
    const bool emulated = chip.find("llvmpipe") != std::string::npos || chip.find("softpipe") != std::string::npos ||
                          chip.find("SwiftShader") != std::string::npos;
    if (chip.empty() || (emulated && wanted != "1")) {
        dmcresource::set_gpu_view_backend(nullptr);
        return false;
    }
    return true;
}

}  // namespace dmc_desktop
