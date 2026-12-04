#include "hoodie_logo.hpp"
#include "mod.hpp"
#include "texture_utils.hpp"

#include "mods/svc/config.h"
#include "mods/svc/file.h"
#include "mods/svc/log.hpp"
#include "mods/svc/texture.h"
#include "mods/svc/ui.h"

#include "JSystem/JUtility/JUTNameTab.h"
#include "d/d_com_inf_game.h"

#include <xxhash.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include <stb_image.h>

#include <cstring>
#include <string>

// Services are imported once in mod.cpp; the headers above declare them for this file.

namespace {
constexpr const char* kLogoArc = "Kmdl";
constexpr const char* kLogoModel = "al.bmd";
constexpr const char* kLogoTexture = "triforce";
constexpr uint32_t kRetryFrames = 30;
constexpr int kMaxLogoSize = 4096;

struct LogoState {
    bool keyReady = false;
    TextureKey key = TEXTURE_KEY_INIT;
    TextureReplacementHandle handle = 0;
    bool applied = false;     // true once the current cvar value has been processed
    std::string appliedPath;  // the cvar value that was processed
    uint32_t retryCountdown = 0;
};

LogoState g_logo;

void toast(const char* body) {
    UiToastDesc desc = UI_TOAST_DESC_INIT;
    desc.type = "warning";
    desc.title_rml = "Hoodie Logo";
    desc.body_rml = body;
    svc_ui->push_toast(mod_ctx, &desc);
}

// Finds the hoodie's triforce texture in the loaded model and builds the key that matches it.
bool load_logo_key() {
    auto* resInfo = dComIfG_getObjectResInfo(kLogoArc);
    if (resInfo == nullptr || resInfo->getArchive() == nullptr) {
        return false;
    }
    auto* model = static_cast<J3DModelData*>(dComIfG_getObjectRes(kLogoArc, kLogoModel));
    if (model == nullptr) {
        return false;
    }
    J3DTexture* tex = model->getTexture();
    JUTNameTab* names = model->getTextureName();
    if (tex == nullptr || names == nullptr) {
        return false;
    }

    for (u16 i = 0; i < tex->getNum(); i++) {
        const char* name = names->getName(i);
        if (name == nullptr || std::strcmp(name, kLogoTexture) != 0) {
            continue;
        }
        auto* header = tex->getResTIMG(i);
        auto& key = g_logo.key;
        key.kind = TEXTURE_KEY_SOURCE;
        key.has_tlut = header->numColors > 0;
        key.width = header->width;
        key.height = header->height;
        key.gx_format = header->format;
        // Match whatever palette the model ships with.
        key.tlut_hash = key.has_tlut ? TEXTURE_TLUT_WILDCARD : 0;

        // Source keys hash only the base mip level of the texel data.
        const auto baseSize =
            get_image_data_size(header->format, header->width, header->height, 1);
        key.texture_hash = XXH64(tex->getImgDataPtr(i), baseSize, 0);

        mods::log::debug("Hoodie logo key ready. {}x{} fmt {} hash {:X}", key.width, key.height,
            key.gx_format, key.texture_hash);
        return true;
    }
    return false;
}

void remove_logo() {
    if (g_logo.handle != 0) {
        svc_texture->unregister(mod_ctx, g_logo.handle);
        g_logo.handle = 0;
    }
}

bool apply_logo(const std::string& location) {
    FileBuffer buffer = FILE_BUFFER_INIT;
    if (svc_file->read_all(mod_ctx, location.c_str(), &buffer) != MOD_OK) {
        mods::log::warn("Hoodie logo: could not read the selected file");
        toast("Could not read that image. Pick it again.");
        return false;
    }

    int width = 0, height = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        static_cast<const stbi_uc*>(buffer.data), static_cast<int>(buffer.size), &width, &height,
        &channels, 4);
    svc_file->free(mod_ctx, &buffer);

    if (pixels == nullptr) {
        mods::log::warn("Hoodie logo: unsupported image ({})", stbi_failure_reason());
        toast("That image could not be decoded. Use PNG, JPG, BMP or TGA.");
        return false;
    }
    if (width > kMaxLogoSize || height > kMaxLogoSize) {
        stbi_image_free(pixels);
        toast("That image is too large. Keep it at 4096x4096 or smaller.");
        return false;
    }

    TextureData data = TEXTURE_DATA_INIT;
    data.data = pixels;
    data.size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    data.width = static_cast<uint32_t>(width);
    data.height = static_cast<uint32_t>(height);
    data.mip_count = 1;
    data.gx_format = GX_TF_RGBA8_PC;  // linear RGBA8, as in the Dusklight TextureService docs

    TextureReplacementHandle newHandle = 0;
    const auto result = svc_texture->register_data(mod_ctx, &g_logo.key, &data, &newHandle);
    stbi_image_free(pixels);  // the service copied the data

    if (result != MOD_OK) {
        mods::log::warn("Hoodie logo: register_data failed ({})", static_cast<int>(result));
        toast("The logo could not be applied.");
        return false;
    }

    // Keep the old logo until the new one is registered, then drop it.
    remove_logo();
    g_logo.handle = newHandle;
    return true;
}
}  // namespace

void hoodie_logo_update() {
    // Wait until the hoodie model is loaded so we can read the triforce texture.
    if (!g_logo.keyReady) {
        if (g_logo.retryCountdown > 0) {
            --g_logo.retryCountdown;
            return;
        }
        g_logo.retryCountdown = kRetryFrames;
        g_logo.keyReady = load_logo_key();
        if (!g_logo.keyReady) {
            return;
        }
    }

    const std::string path = get_str_option(get_cvars().hoodieLogoPath, "");
    if (g_logo.applied && path == g_logo.appliedPath) {
        return;
    }
    g_logo.applied = true;
    g_logo.appliedPath = path;

    if (path.empty()) {
        remove_logo();  // back to the original triforce
        return;
    }
    apply_logo(path);
}

void hoodie_logo_shutdown() {
    remove_logo();
    g_logo = LogoState{};
}
