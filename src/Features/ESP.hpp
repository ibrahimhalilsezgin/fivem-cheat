#pragma once
#include <windows.h>
#include "../Core/Memory.hpp"
#include "../Game/Offsets.hpp"

namespace Feat {
    struct V3 { float x, y, z; };
    struct V2 { float x, y; };

    class Vis {
    public:
        static void Draw(HDC hdc, int sw, int sh);
        static void UpdatePlayers();
        static bool KillSelected();
        static bool bOn;
        static char Status[128];
        static char KillStatus[64];
        static int Selected;

        struct PlayerEntry {
            V3 pos;
            float hp;
            uintptr_t ped;
            uintptr_t info;
            int netId;
            char name[32];
        };
        static PlayerEntry Players[64];
        static int Count;
    };
}
