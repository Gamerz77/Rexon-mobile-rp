//
// Upd by Bkuzn on 12.12.2025.
//

#include "MobileMenu.h"
#include "patch.h"
#include "game/game.h"
#include "../../net/netgame.h"
#include "../../java/jniutil.h"
#include "gamesettings.h"
extern CNetGame* pNetGame;
extern CJavaWrapper* pJavaWrapper;

CMobileMenu* gMobileMenu;
bool MobileMenuBool = false;

void (*InitForPause)(uintptr* thiz);
void (*CMobileMenu__Unload)(uintptr* thiz);
void (*CMobileMenu__Initiliaze)(uintptr* thiz);
void (*CMobileMenu__0CMobileMenu)(uintptr* thiz);

bool bAFKInitialized = false;

static uint32_t g_lastCustomPause = 0;

void InitForPause_hook(uintptr* thiz)
{
    // OUR pause menu replaces the stock one: the stock menu is never opened, so there is nothing to fight with
    // (no flicker, no stock buttons). Turn it off in Settings > Interface > "Custom pause menu" to get the stock one back.
    if (GameSettings_CustomPauseOn() && pJavaWrapper) {
        const uint32_t now = GetTickCount();
        if (now - g_lastCustomPause > 500) {   // this function can be called several times for one tap
            g_lastCustomPause = now;
            pJavaWrapper->OpenCustomPause();
        }
        return;   // the original InitForPause is NOT called
    }
    if(!bAFKInitialized) {
        MobileMenuBool = true;
        bAFKInitialized = true;
        pJavaWrapper->HideHud();
        pJavaWrapper->HideSpeed();
        pJavaWrapper->SetPauseState(true);    // hides the Flutter / native overlays (dialogs, menus) while the map is open
    }
    InitForPause(thiz);
}

void CMobileMenu__Unload_hook(uintptr* thiz) {
    MobileMenuBool = false;
    bAFKInitialized = false;
    pJavaWrapper->ShowHud();
    pJavaWrapper->HideSpeed();
    pJavaWrapper->SetPauseState(false);
    CMobileMenu__Unload(thiz);
}

void CMobileMenu__Initiliaze_hook(uintptr* thiz) {
    MobileMenuBool = false;
    bAFKInitialized = false;
    CMobileMenu__Initiliaze(thiz);
}

void CMobileMenu__0CMobileMenu_hook(uintptr* thiz) {
    MobileMenuBool = false;
    bAFKInitialized = false;
    CMobileMenu__0CMobileMenu(thiz);
}

void CMobileMenu::InjectHooks() {
    gMobileMenu = (CMobileMenu*)(g_libGTASA + (VER_x32 ? 0x006E0074 : 0x8BE780));

    CHook::InlineHook("_ZN10MobileMenu12InitForPauseEv", &InitForPause_hook, &InitForPause);
    CHook::InlineHook("_ZN10MobileMenu6UnloadEv", &CMobileMenu__Unload_hook, &CMobileMenu__Unload);
    //CHook::InlineHook("_ZN10MobileMenuD2Ev", &CMobileMenu__0CMobileMenu_hook, &CMobileMenu__0CMobileMenu);
    //CHook::InlineHook("j__ZN10MobileMenu10InitializeEv", &CMobileMenu__Initiliaze_hook, &CMobileMenu__Initiliaze);
}