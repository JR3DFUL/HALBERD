// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: what mods can call of HALBERD's, imported from "*" (see
// mod-api/halberd_mod.h).

#include <atomic>
#include <cstdint>
#include <random>
#include <string>

#include "librecomp/helpers.hpp"
#include "librecomp/mods.hpp"
#include "librecomp/overlays.hpp"
#include "ultramodern/ultramodern.hpp"

#include "halberd.hpp"
#include "online.hpp"
#include "settings.hpp"
#include "online_sync.hpp"
#include "visitors.hpp"

namespace {

std::atomic<int> g_full_health{6};

std::string id_of(size_t mod_index) {
    return recomp::mods::get_mod_id(mod_index);
}

void mod_on(uint8_t*, recomp_context* ctx, size_t mod_index) {
    ctx->r2 = halberd::included_mod_on(id_of(mod_index)) ? 1 : 0;
}

void picture_width(uint8_t*, recomp_context* ctx) {
    ctx->f0.fl = halberd::widescreen_factor();
}

void picture_cut(uint8_t*, recomp_context* ctx) {
    // (border_zoom.cpp: 16/15 as large, the lines from 10 to 230 on kBorderCropRows.)
    ctx->f0.fl = halberd::settings().remove_black_border ? 110.0f - float(halberd::kBorderCropRows) / 2.0f * 15.0f / 16.0f : 0.0f;
}

void picture_scale(uint8_t*, recomp_context* ctx) {
    ctx->f0.fl = ultramodern::get_resolution_scale();
}

void hud_width(uint8_t*, recomp_context* ctx) {
    ctx->r2 = static_cast<gpr>(halberd::long_hud_width());
}

void hud_picture(uint8_t*, recomp_context* ctx) {
    ctx->r2 = static_cast<gpr>(static_cast<int32_t>(halberd::long_hud_picture()));
}

void random_number(uint8_t*, recomp_context* ctx) {
    static std::mt19937 any{std::random_device{}()};
    ctx->r2 = static_cast<gpr>(static_cast<int32_t>(halberd::online::in_step()     ? halberd::online::step_chance()
                                                      : halberd::online::own_games() ? halberd::visitors::battle_luck()
                                                                                     : any()));
}

void set_full_health(uint8_t*, recomp_context* ctx) {
    const int32_t health = static_cast<int32_t>(ctx->r4);
    if (health >= 1 && health <= 6) g_full_health.store(health);
}

void option_line(uint8_t* rdram, recomp_context* ctx, size_t mod_index) {
    const std::string line = halberd::mod_option_line(id_of(mod_index), _arg_string<0>(rdram, ctx));
    const gpr out = ctx->r5;
    const size_t size = static_cast<uint32_t>(ctx->r6);
    const bool ok = !line.empty() && line.size() < size;
    for (size_t i = 0; ok && i <= line.size(); i++) MEM_B(i, out) = i < line.size() ? line[i] : 0;
    ctx->r2 = ok ? 1 : 0;
}

void option_pick(uint8_t* rdram, recomp_context* ctx, size_t mod_index) {
    ctx->r2 = static_cast<gpr>(static_cast<int32_t>(halberd::mod_option_pick(id_of(mod_index), _arg_string<0>(rdram, ctx))));
}

void option_unread(uint8_t* rdram, recomp_context* ctx, size_t mod_index) {
    halberd::mod_option_unread(id_of(mod_index), _arg_string<0>(rdram, ctx));
}

} // namespace

int halberd::kirby_full_health() {
    return g_full_health.load();
}

void halberd::register_mod_exports() {
    using namespace recomp::overlays;
    register_ext_base_export("halberd_mod_on", mod_on);
    register_ext_base_export("halberd_option_line", option_line);
    register_ext_base_export("halberd_option_pick", option_pick);
    register_ext_base_export("halberd_option_unread", option_unread);
    register_base_export("halberd_random", random_number);
    register_base_export("halberd_widescreen_factor", picture_width);
    register_base_export("halberd_picture_cut", picture_cut);
    register_base_export("halberd_picture_scale", picture_scale);
    register_base_export("halberd_hud_width", hud_width);
    register_base_export("halberd_hud_picture", hud_picture);
    register_base_export("halberd_set_full_health", set_full_health);
    register_base_export("halberd_game_kirby", mod_game_kirby);
    register_base_export("halberd_set_kirby", mod_set_kirby);
}
