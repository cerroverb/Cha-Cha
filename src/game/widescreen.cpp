// Widescreen (issue #5, after the idea of the ultrawide pack for MH3U on the console emulator, which shows which values
// change; our own code). Hooks inside game functions (config/hooks.txt), status: wip - seen in headless captures
// at 2560x1080 and 3840x1080 in the village and Port Tanzia, not yet in a hunt.
//
// - Camera: each frame sCamera::vf6 (0x02BA0238) sets every camera's aspect (uCamera +0x38) from its viewport's
//   integer rectangle, f11 = (x1 - x0) / (y1 - y0) at 0x02BA0474 (r0 = width, r8 = height), stored next and turned into
//   the projection afterwards. For the full-screen 16:9 viewport (the TV's) the aspect is multiplied by the widescreen
//   factor: the vertical field of view stays, more is seen to the sides. The renderer makes the TV-sized targets that
//   much wider (gfx::set_widescreen), so the game's 1280x720 viewport covers the wider image.
// - Name tags: the tags over party members and Felynes are placed in HUD space as x = fraction x width (fraction 0..1
//   across the screen from the camera's projection, width from the screen size function 0x02617CE0). The renderer
//   squeezes the HUD into the middle 16:9, so the fraction is spread around the centre by the same factor:
//   ((fraction - 0.5) x factor + 0.5) x width, right after each fmuls f1 (0x02618214 / 0x026182BC: f7 x f8;
//   0x026189D4 / 0x02618A7C: f0 x f7).
// - 16:10 (a factor below 1): the picture is taller than 16:9 instead of wider. The aspect is multiplied the same way,
//   and the vertical field of view is widened to keep the horizontal one, so more is seen above and below and nothing
//   is cropped: tan(fov' / 2) = tan(fov / 2) / factor. sCamera::vf6 copies each camera's mFov (uCamera +0x3C, degrees;
//   +0x38 is the aspect, names from uCamera::createProperty) twice, for the frustum (lfs f8 at 0x02BA0AD8, the aspect
//   in f7) and the viewport (lfs f28 at 0x02BA0D30, the aspect in f29); both copies are widened, only for cameras whose
//   aspect was set from the TV viewport above. Name tags are spread in y instead of x: y = fraction x height is
//   f27 = f10 x f11 before 0x02618214 / 0x026182BC, f31 = f9 x f10 before 0x026189D4 and right after 0x02618A7C
//   (hooked at 0x02618A80).
#include "widescreen.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>
#include <numbers>
#include <cstdio>
#include <string_view>

#include "functions.h"

namespace mh3u::game {
namespace {

constexpr float kGameAspect = 16.0f / 9.0f;
constexpr float kMinFactor = 1.6f / kGameAspect;  // 16:10
constexpr float kMaxFactor = 3.0f;

std::atomic<float> g_factor{1.0f};

float factor() { return g_factor.load(std::memory_order_relaxed); }

PPC_FUNC(camera_aspect) {
    const float k = factor();
    if (k == 1.0f) return;
    const int32_t w = static_cast<int32_t>(ctx.r[0]), h = static_cast<int32_t>(ctx.r[8]);
    // the full-screen 16:9 views only (the TV's 1280x720; 1920x1080 for a 1080p TV mode); smaller views keep theirs
    if (w < 1280 || w * 9 != h * 16) return;
    const double v = ppc::round_single(ctx.f[11].ps0 * k);
    ctx.f[11].ps0 = ctx.f[11].ps1 = v;
}

// a 16:10 picture: the field of view (degrees) in fov_reg widened, if aspect_reg holds an aspect set by camera_aspect
void widen_fov(ppc::Context& ctx, int fov_reg, int aspect_reg) {
    const float k = factor();
    if (k >= 1.0f || std::fabs(ctx.f[aspect_reg].ps0 - kGameAspect * k) > 1e-3) return;
    constexpr double kHalfDegreeInRadians = std::numbers::pi / 360.0;
    const double half = ctx.f[fov_reg].ps0 * kHalfDegreeInRadians;
    const double v = ppc::round_single(std::atan(std::tan(half) / k) / kHalfDegreeInRadians);
    ctx.f[fov_reg].ps0 = ctx.f[fov_reg].ps1 = v;
}
PPC_FUNC(dbg_proj) {
    static int n = 0; if (n++ > 30) return;
    const uint32_t m = ctx.r[1] + 0x60, cam = ctx.r[23];
    std::printf("DBG proj cam %08X fov %f aspect %f |", cam, ppc::ldf32(base, cam + 0x3C), ppc::ldf32(base, cam + 0x38));
    for (int i = 0; i < 16; ++i) std::printf(" %.4f", ppc::ldf32(base, m + 4 * i));
    std::printf("\n");
}
PPC_FUNC(camera_fov_frustum) { widen_fov(ctx, 8, 7); }
PPC_FUNC(camera_fov_viewport) { widen_fov(ctx, 28, 29); }

// a HUD-space coordinate (fraction 0..1 of the screen x size) spread around the centre into out
void spread(ppc::Context& ctx, int out, int frac, int size, float k) {
    const double v = ppc::round_single(((ctx.f[frac].ps0 - 0.5) * k + 0.5) * ctx.f[size].ps0);
    ctx.f[out].ps0 = ctx.f[out].ps1 = v;
}
// x in f1 for a wider picture, y in y_out for a taller one
void tag(ppc::Context& ctx, int x_frac, int width, int y_out, int y_frac, int height) {
    const float k = factor();
    if (k > 1.0f) spread(ctx, 1, x_frac, width, k);
    else if (k < 1.0f) spread(ctx, y_out, y_frac, height, 1.0f / k);
}
PPC_FUNC(tag_f7_f8) { tag(ctx, 7, 8, 27, 10, 11); }
PPC_FUNC(tag_f0_f7) { tag(ctx, 0, 7, 31, 9, 10); }
PPC_FUNC(tag_x_f0_f7) {  // 0x02618A7C: its y comes next, in tag_y_f9_f10
    const float k = factor();
    if (k > 1.0f) spread(ctx, 1, 0, 7, k);
}
PPC_FUNC(tag_y_f9_f10) {
    const float k = factor();
    if (k < 1.0f) spread(ctx, 31, 9, 10, 1.0f / k);
}

}  // namespace

namespace {
std::atomic<int> g_mode{1};
constexpr const char* kModeNames[] = {"auto", "16:9", "21:9", "32:9", "16:10"};
constexpr int kModeCount = static_cast<int>(std::size(kModeNames));
}  // namespace

int aspect_mode_from(const char* v) {
    for (int i = 0; i < kModeCount; ++i)
        if (std::string_view(v) == kModeNames[i]) return i;
    return 1;
}
const char* aspect_mode_name(int mode) { return kModeNames[std::clamp(mode, 0, kModeCount - 1)]; }
void set_aspect_mode(int mode) { g_mode = std::clamp(mode, 0, kModeCount - 1); }
int aspect_mode() { return g_mode; }

float aspect_factor(int mode, int width, int height) {
    switch (mode) {
        case 2: return 64.0f / 27.0f / (16.0f / 9.0f);  // "21:9" screens are 64:27 (2560x1080, 3440x1440 is 43:18)
        case 3: return 2.0f;
        case 4: return kMinFactor;
        case 0: {
            if (width <= 0 || height <= 0) return 1.0f;
            const float k = static_cast<float>(width) / static_cast<float>(height) / kGameAspect;
            return std::fabs(k - 1.0f) < 0.01f ? 1.0f : std::clamp(k, kMinFactor, kMaxFactor);
        }
        default: return 1.0f;
    }
}

void set_widescreen(float k) { g_factor.store(std::clamp(std::isfinite(k) ? k : 1.0f, kMinFactor, kMaxFactor)); }
float widescreen() { return factor(); }

void register_widescreen() {
    ppc::set_hook(0x02BA0474, &camera_aspect);
    ppc::set_hook(0x02BA0AD8, &camera_fov_frustum);
    ppc::set_hook(0x02BA068C, &dbg_proj);
    ppc::set_hook(0x02BA07CC, &dbg_proj);
    ppc::set_hook(0x02BA0D30, &camera_fov_viewport);
    ppc::set_hook(0x02618214, &tag_f7_f8);
    ppc::set_hook(0x026182BC, &tag_f7_f8);
    ppc::set_hook(0x026189D4, &tag_f0_f7);
    ppc::set_hook(0x02618A7C, &tag_x_f0_f7);
    ppc::set_hook(0x02618A80, &tag_y_f9_f10);
}

}  // namespace mh3u::game
