#pragma once
#include "../Core/Memory.hpp"
#include "../Game/Offsets.hpp"

namespace Feat {
    class LP {
    public:
        static void Tick();
        static void Teleport();
        static char Status[128];

        static bool bGod;
        static bool bArm;
        static bool bNoclip;
        static bool bNoRecoil;
        static bool bVehicleGod;
        static bool bNoWanted;

    private:
        static uintptr_t _GetPed();
    };
}
