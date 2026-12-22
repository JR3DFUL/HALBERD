// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: path tracing, a triangle over the whole target at the far
// plane: a depth test for what is nearer than it leaves only the scene.

void VSMain(in uint id : SV_VertexID, out float4 pos : SV_Position) {
    const float2 uv = float2((id == 2) ? 2.0f : 0.0f, (id == 1) ? 2.0f : 0.0f);
    pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 1.0f, 1.0f);
}
