#include "gpu.h"

#include <cstdlib>
#include <string>
#include <string_view>

#include "dmcresource/view_gpu.h"
#if defined(_WIN32)
#include "windows/d3d11_view_backend.h"
#else
#include "android/gles_view_backend.h"
#endif

namespace dmc_desktop {
namespace {

std::string wish() {
#if defined(_MSC_VER)
    char value[8]{};
    std::size_t length = 0U;
    return getenv_s(&length, value, sizeof value, "DMC_READER_GPU") == 0 ? std::string{value} : std::string{};
#else
    const char* value = std::getenv("DMC_READER_GPU");
    return value != nullptr ? value : "";
#endif
}

}  // namespace

bool install_gpu() {
    const std::string wanted = wish();
    if (wanted == "0") return false;
#if defined(_WIN32)
    dmcviewer::install_d3d11_view_backend(wanted == "1");
#else
    dmcviewer::install_gles_view_backend();
#endif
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
