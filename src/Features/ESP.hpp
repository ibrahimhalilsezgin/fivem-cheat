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
        static bool bOn;
        static char Status[128];

        struct PlayerEntry { V3 pos; float hp; uintptr_t ped; };
        static PlayerEntry Players[64];
        static int Count;

    private:
        static bool _W2S(V3 p, V2& s, float* m, int sw, int sh);
    };
}
