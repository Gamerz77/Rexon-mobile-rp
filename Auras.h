#pragma once

#include <cstdint>

// Player auras: flames around the body, lightning cracks or a magic circle on the ground, rising sparks.
//  - the server says who has which aura (Pawn Aura_Set -> WebUI "fx:aura" -> SAMP.java -> Auras::Set)
//  - the textures are greyscale masks from the APK (assets/aura/*.png, design/aura/make_aura_textures.py),
//    decoded by Java (AuraTextures.java -> Auras::SetMask) and tinted here per style
//  - drawn every frame from RenderEffects() (hooks.cpp), after the coronas; settings switch GS_AURAS
// docs/AURA.md
namespace Auras
{
    enum Tex
    {
        TEX_FLAME = 0,   // 4 x 4 animation frames of a flame tongue
        TEX_CRACKS = 1,  // 2 x 2 lightning-crack decals
        TEX_CIRCLE = 2,  // magic circle
        TEX_GLOW = 3,    // soft round glow
        TEX_COUNT
    };

    // style ids (same as AURA_* in server/aura.pwn)
    enum Style
    {
        NONE = 0, VOID_FLAME = 1, INFERNO = 2, FROST = 3, ROYAL = 4, TOXIC = 5, BLOOD = 6, CIRCLE = 7, STORM = 8,
        STYLE_COUNT
    };

    void Set(int playerId, int style);                                  // any thread
    void ClearAll();                                                    // any thread
    void SetMask(int slot, int width, int height, const uint8_t* gray); // any thread (copied)
    void Render();                                                      // render thread (RenderEffects)
}
