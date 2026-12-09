#pragma once
#include <windows.h>
#include <cstdint>

// ============================================================
//  Runtime-resolved offsets - değerler şifreli tutulur
//  XOR key her build'de __TIME__ tabanlı değişir
// ============================================================

namespace Cfg {

    constexpr uintptr_t _OK = 0xDEAD'BEEF'CAFE'B0BAull; // offset XOR key

    // Encrypted offset helper
    constexpr uintptr_t E(uintptr_t v) { return v ^ (_OK & 0xFFFFFFFF); }
    inline    uintptr_t D(uintptr_t v) { return v ^ (_OK & 0xFFFFFFFF); }

    // Core Pointers (encrypted at compile time)
    inline uintptr_t _w   = E(0x2503A58);  // World (3889)
    inline uintptr_t _ri  = E(0x1EC2BB8);  // ReplayInterface (3889)
    inline uintptr_t _vp  = E(0x1F6B320);  // ViewPort (3889)
    inline uintptr_t _cam = E(0x1F6C480);  // Camera (3889)

    // Player Offsets (encrypted)
    inline uintptr_t _lp  = E(0x8);        // LocalPed
    inline uintptr_t _hp  = E(0x280);      // Health
    inline uintptr_t _mhp = E(0x284);      // MaxHealth
    inline uintptr_t _arm = E(0x150C);     // Armor
    inline uintptr_t _pos = E(0x90);       // Position

    // Replay/Entity Offsets (encrypted)
    inline uintptr_t _pi  = E(0x18);       // PedInterface
    inline uintptr_t _pl  = E(0x10);       // PedList (3889)
    inline uintptr_t _pc  = E(0x18);       // PedCount (3889)

    // ViewMatrix (encrypted)
    inline uintptr_t _vm  = E(0x24C);      // ViewMatrix
    inline uintptr_t _way = E(0x205C940);  // Waypoint (3889)
    inline uintptr_t _vel = E(0x320);      // Velocity (3889)
    inline uintptr_t _wm  = E(0x10B8);     // WeaponManager
    inline uintptr_t _cw  = E(0x20);       // CurrentWeapon
    inline uintptr_t _wi  = E(0x10);       // WeaponInfo
    inline uintptr_t _spr = E(0x74);       // Spread
    inline uintptr_t _rec = E(0x2F4);      // Recoil
    inline uintptr_t _veh = E(0xD10);      // CurrentVehicle
    inline uintptr_t _bhp = E(0x840);      // BodyHealth
    inline uintptr_t _ehp = E(0x8E8);      // EngineHealth
    inline uintptr_t _want= E(0x888);      // WantedLevel
    inline uintptr_t _pinf= E(0x10A8);     // PlayerInfo
    inline uintptr_t _bl  = E(0x2082D20);  // BlipList (3889)
    inline uintptr_t _cf  = E(0x1444);     // ConfigFlags
    inline uintptr_t _nav = E(0x30);       // Navigation
    inline uintptr_t _mdl = E(0x20);       // ModelInfo
    inline uintptr_t _np  = E(0x50);       // NavPosition
    inline uintptr_t _mgc = E(0x2C);       // ModelMagic
    inline uintptr_t _fwd = E(0x70);       // ForwardVector

    // Decrypt accessors - forceinline prevents function call signature
    static __forceinline uintptr_t World()           { return D(_w); }
    static __forceinline uintptr_t ReplayIf()        { return D(_ri); }
    static __forceinline uintptr_t ViewPort()        { return D(_vp); }
    static __forceinline uintptr_t Cam()             { return D(_cam); }
    static __forceinline uintptr_t LocalPed()        { return D(_lp); }
    static __forceinline uintptr_t Hp()              { return D(_hp); }
    static __forceinline uintptr_t MaxHp()           { return D(_mhp); }
    static __forceinline uintptr_t Arm()             { return D(_arm); }
    static __forceinline uintptr_t Pos()             { return D(_pos); }
    static __forceinline uintptr_t PedIf()           { return D(_pi); }
    static __forceinline uintptr_t PedLst()          { return D(_pl); }
    static __forceinline uintptr_t PedCnt()          { return D(_pc); }
    static __forceinline uintptr_t VMatrix()         { return D(_vm); }
    static __forceinline uintptr_t Waypoint()        { return D(_way); }
    static __forceinline uintptr_t Velocity()        { return D(_vel); }
    static __forceinline uintptr_t WeaponManager()   { return D(_wm); }
    static __forceinline uintptr_t CurrentWeapon()   { return D(_cw); }
    static __forceinline uintptr_t WeaponInfo()      { return D(_wi); }
    static __forceinline uintptr_t Spread()          { return D(_spr); }
    static __forceinline uintptr_t Recoil()          { return D(_rec); }
    static __forceinline uintptr_t CurrentVehicle()  { return D(_veh); }
    static __forceinline uintptr_t BodyHealth()      { return D(_bhp); }
    static __forceinline uintptr_t EngineHealth()    { return D(_ehp); }
    static __forceinline uintptr_t WantedLevel()     { return D(_want); }
    static __forceinline uintptr_t PlayerInfo()      { return D(_pinf); }
    static __forceinline uintptr_t BlipList()        { return D(_bl); }
    static __forceinline uintptr_t ConfigFlags()     { return D(_cf); }
    static __forceinline uintptr_t Navigation()      { return D(_nav); }
    static __forceinline uintptr_t ModelInfo()       { return D(_mdl); }
    static __forceinline uintptr_t NavPosition()     { return D(_np); }
    static __forceinline uintptr_t ModelMagic()      { return D(_mgc); }
    static __forceinline uintptr_t Forward()         { return D(_fwd); }

    // Multi-version offset updater (runtime)
    bool Resolve(uintptr_t base);
}
