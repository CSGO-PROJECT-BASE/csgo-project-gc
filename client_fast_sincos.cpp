#include "stdafx.h"
#include "client_fast_sincos.h"
#include "config.h"
#include "platform.h"

// See client_fast_sincos.h (3 Dec 2026).
//
// WHAT THE GAME DOES (client.dll, 2023 build; offsets from the image base)
//
// 0x86C040 AngleQuaternion(const RadianEuler &in, Quaternion &out)
//          ecx = the three angles, edx = the quaternion, no stack arguments,
//          bare ret. Each half angle goes through the x87 "fsincos".
// 0x86AA60 AngleMatrix(const QAngle &in, matrix3x4_t &out)
//          ecx = the three angles in degrees, edx = the matrix, same shape.
// Four more of the same family, added later the same night:
// 0x86C160 AngleQuaternion(const QAngle &in, Quaternion &out), degrees
// 0x86A500 AngleVectors(const QAngle &in, Vector *forward)
// 0x86ABC0 AngleIMatrix(const QAngle &in, matrix3x4_t &out)
// (MatrixAngles at 0x869CC0 has the same trouble with three x87 "fpatan",
// but the C library's atan2 turned out to use fpatan too, so it is left as
// it is.)
// 0x86A5A0 AngleVectors(const QAngle &in, Vector *forward, Vector *right,
//          Vector *up): ecx, edx, then right and up on the stack, which the
//          caller takes off again (bare ret). Any of the three may be null.
//
// Both are the hottest functions in client.dll in the FPS benchmark (2.3%
// and 1.0% of the game's main thread on their own, more counting their
// callers' waits on the bone setup threads). Nearly all of that is fsincos,
// an old x87 instruction that takes 50 to 120 clock cycles on today's
// processors.
//
// The replacements below do exactly the same multiplications and additions,
// in the same order, on floats, so the results are the same bits. Only the
// sines and cosines are worked out differently: in double precision with a
// short polynomial, which is several times faster and accurate to far below
// one step of a float, so they round to the same floats as fsincos does.
// Before anything is changed both are checked against the game's own
// functions on 20,000 angles; if any result differs by more than one step of
// a float (none should differ at all) nothing is changed.
//
// The jump into the replacement is written as one aligned 8-byte write, so a
// bone setup thread running the function at that moment sees either all of
// the old bytes or all of the new ones.

#if defined(_WIN32) && !defined(_WIN64) && defined(_MSC_VER)

#include <cmath>
#include <cstdint>
#include <cstring>
#include <windows.h>

namespace ClientFastSinCos
{

namespace
{

// The game's two functions, whole, as in the 2023 client.dll. 0x100 marks
// the bytes of an address to a constant (0.5, pi/180, the sign mask), which
// moves when Windows loads the file somewhere else. Each must be found
// exactly once.
const uint16_t kAngleQuaternion[] = {
    0x055, 0x08B, 0x0EC, 0x083, 0x0EC, 0x024, 0x0F3, 0x00F, 0x010, 0x041, 0x008, 0x08D, 0x045, 0x0E0, 0x0F3, 0x00F,
    0x010, 0x00D, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F0, 0x08D, 0x045, 0x0DC,
    0x056, 0x08B, 0x0F2, 0x089, 0x045, 0x0EC, 0x0F3, 0x00F, 0x011, 0x045, 0x0F4, 0x0D9, 0x045, 0x0F4, 0x0D9, 0x0FB,
    0x08B, 0x055, 0x0F0, 0x08B, 0x045, 0x0EC, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x041, 0x004, 0x08D,
    0x045, 0x0E8, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F0, 0x08D, 0x045, 0x0E4, 0x089, 0x045, 0x0F4, 0x0F3,
    0x00F, 0x011, 0x045, 0x0EC, 0x0D9, 0x045, 0x0EC, 0x0D9, 0x0FB, 0x08B, 0x055, 0x0F0, 0x08B, 0x045, 0x0F4, 0x0D9,
    0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x001, 0x08D, 0x045, 0x0FC, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045,
    0x0F0, 0x08D, 0x045, 0x0F8, 0x089, 0x045, 0x0F4, 0x0F3, 0x00F, 0x011, 0x045, 0x0EC, 0x0D9, 0x045, 0x0EC, 0x0D9,
    0x0FB, 0x08B, 0x055, 0x0F0, 0x08B, 0x045, 0x0F4, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x065, 0x0F8,
    0x0F3, 0x00F, 0x059, 0x065, 0x0E8, 0x0F3, 0x00F, 0x010, 0x055, 0x0FC, 0x0F3, 0x00F, 0x059, 0x055, 0x0E4, 0x0F3,
    0x00F, 0x010, 0x07D, 0x0E0, 0x00F, 0x028, 0x0CC, 0x0F3, 0x00F, 0x010, 0x075, 0x0DC, 0x00F, 0x028, 0x0C2, 0x0F3,
    0x00F, 0x059, 0x0E6, 0x0F3, 0x00F, 0x059, 0x0D7, 0x0F3, 0x00F, 0x059, 0x0CF, 0x0F3, 0x00F, 0x058, 0x0E2, 0x0F3,
    0x00F, 0x059, 0x0C6, 0x0F3, 0x00F, 0x010, 0x055, 0x0FC, 0x0F3, 0x00F, 0x059, 0x055, 0x0E8, 0x0F3, 0x00F, 0x05C,
    0x0C8, 0x0F3, 0x00F, 0x011, 0x066, 0x004, 0x0F3, 0x00F, 0x010, 0x065, 0x0F8, 0x0F3, 0x00F, 0x059, 0x065, 0x0E4,
    0x0F3, 0x00F, 0x011, 0x00E, 0x00F, 0x028, 0x0CA, 0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x0CE, 0x0F3, 0x00F,
    0x059, 0x0C7, 0x0F3, 0x00F, 0x059, 0x0E6, 0x0F3, 0x00F, 0x059, 0x0D7, 0x0F3, 0x00F, 0x05C, 0x0C8, 0x0F3, 0x00F,
    0x058, 0x0E2, 0x0F3, 0x00F, 0x011, 0x04E, 0x008, 0x0F3, 0x00F, 0x011, 0x066, 0x00C, 0x05E, 0x08B, 0x0E5, 0x05D,
    0x0C3,
};

const uint16_t kAngleMatrix[] = {
    0x055, 0x08B, 0x0EC, 0x083, 0x0EC, 0x024, 0x0F3, 0x00F, 0x010, 0x041, 0x004, 0x08D, 0x045, 0x0EC, 0x0F3, 0x00F,
    0x010, 0x00D, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F4, 0x08D, 0x045, 0x0E8,
    0x056, 0x08B, 0x0F2, 0x089, 0x045, 0x0F0, 0x0F3, 0x00F, 0x011, 0x045, 0x0F8, 0x0D9, 0x045, 0x0F8, 0x0D9, 0x0FB,
    0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F0, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x001, 0x08D, 0x045,
    0x0FC, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F4, 0x08D, 0x045, 0x0E4, 0x089, 0x045, 0x0F8, 0x0F3, 0x00F,
    0x011, 0x045, 0x0F0, 0x0D9, 0x045, 0x0F0, 0x0D9, 0x0FB, 0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F8, 0x0D9, 0x01A,
    0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x041, 0x008, 0x08D, 0x045, 0x0DC, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045,
    0x0F4, 0x08D, 0x045, 0x0E0, 0x089, 0x045, 0x0F8, 0x0F3, 0x00F, 0x011, 0x045, 0x0F0, 0x0D9, 0x045, 0x0F0, 0x0D9,
    0x0FB, 0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F8, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x07D, 0x0EC,
    0x0F3, 0x00F, 0x010, 0x045, 0x0FC, 0x0F3, 0x00F, 0x010, 0x075, 0x0E8, 0x0F3, 0x00F, 0x010, 0x06D, 0x0E0, 0x0F3,
    0x00F, 0x010, 0x05D, 0x0E4, 0x00F, 0x028, 0x0D5, 0x0F3, 0x00F, 0x010, 0x065, 0x0DC, 0x0F3, 0x00F, 0x059, 0x0C7,
    0x0C7, 0x046, 0x00C, 0x000, 0x000, 0x000, 0x000, 0x0F3, 0x00F, 0x059, 0x0D3, 0x0C7, 0x046, 0x01C, 0x000, 0x000,
    0x000, 0x000, 0x0F3, 0x00F, 0x011, 0x006, 0x0F3, 0x00F, 0x010, 0x045, 0x0FC, 0x0F3, 0x00F, 0x059, 0x0C6, 0x00F,
    0x028, 0x0CA, 0x0C7, 0x046, 0x02C, 0x000, 0x000, 0x000, 0x000, 0x0F3, 0x00F, 0x059, 0x0CF, 0x0F3, 0x00F, 0x011,
    0x046, 0x010, 0x00F, 0x028, 0x0C3, 0x00F, 0x057, 0x005, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x011, 0x046,
    0x020, 0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x0C6, 0x0F3, 0x00F, 0x059, 0x0D6, 0x0F3, 0x00F, 0x05C, 0x0C8,
    0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x0C7, 0x0F3, 0x00F, 0x058, 0x0D0, 0x0F3, 0x00F, 0x011, 0x04E, 0x004,
    0x00F, 0x028, 0x0C5, 0x0F3, 0x00F, 0x059, 0x045, 0x0FC, 0x0F3, 0x00F, 0x011, 0x056, 0x014, 0x00F, 0x028, 0x0D4,
    0x0F3, 0x00F, 0x059, 0x065, 0x0FC, 0x0F3, 0x00F, 0x059, 0x0D3, 0x0F3, 0x00F, 0x011, 0x046, 0x024, 0x00F, 0x028,
    0x0C5, 0x0F3, 0x00F, 0x059, 0x0C6, 0x00F, 0x028, 0x0CA, 0x0F3, 0x00F, 0x059, 0x0EF, 0x0F3, 0x00F, 0x059, 0x0CF,
    0x0F3, 0x00F, 0x059, 0x0D6, 0x0F3, 0x00F, 0x058, 0x0C8, 0x0F3, 0x00F, 0x011, 0x066, 0x028, 0x0F3, 0x00F, 0x05C,
    0x0D5, 0x0F3, 0x00F, 0x011, 0x04E, 0x008, 0x0F3, 0x00F, 0x011, 0x056, 0x018, 0x05E, 0x08B, 0x0E5, 0x05D, 0x0C3,
};

const uint16_t kAngleQuaternionDeg[] = {
    0x055, 0x08B, 0x0EC, 0x083, 0x0EC, 0x024, 0x0F3, 0x00F, 0x010, 0x041, 0x004, 0x08D, 0x045, 0x0E0, 0x0F3, 0x00F,
    0x010, 0x00D, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F0, 0x08D, 0x045, 0x0DC,
    0x056, 0x08B, 0x0F2, 0x089, 0x045, 0x0EC, 0x0F3, 0x00F, 0x011, 0x045, 0x0F4, 0x0D9, 0x045, 0x0F4, 0x0D9, 0x0FB,
    0x08B, 0x055, 0x0F0, 0x08B, 0x045, 0x0EC, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x001, 0x08D, 0x045,
    0x0E8, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F0, 0x08D, 0x045, 0x0E4, 0x089, 0x045, 0x0F4, 0x0F3, 0x00F,
    0x011, 0x045, 0x0EC, 0x0D9, 0x045, 0x0EC, 0x0D9, 0x0FB, 0x08B, 0x055, 0x0F0, 0x08B, 0x045, 0x0F4, 0x0D9, 0x01A,
    0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x041, 0x008, 0x08D, 0x045, 0x0FC, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045,
    0x0F0, 0x08D, 0x045, 0x0F8, 0x089, 0x045, 0x0F4, 0x0F3, 0x00F, 0x011, 0x045, 0x0EC, 0x0D9, 0x045, 0x0EC, 0x0D9,
    0x0FB, 0x08B, 0x055, 0x0F0, 0x08B, 0x045, 0x0F4, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x065, 0x0F8,
    0x0F3, 0x00F, 0x059, 0x065, 0x0E8, 0x0F3, 0x00F, 0x010, 0x055, 0x0FC, 0x0F3, 0x00F, 0x059, 0x055, 0x0E4, 0x0F3,
    0x00F, 0x010, 0x07D, 0x0E0, 0x00F, 0x028, 0x0CC, 0x0F3, 0x00F, 0x010, 0x075, 0x0DC, 0x00F, 0x028, 0x0C2, 0x0F3,
    0x00F, 0x059, 0x0E6, 0x0F3, 0x00F, 0x059, 0x0D7, 0x0F3, 0x00F, 0x059, 0x0CF, 0x0F3, 0x00F, 0x058, 0x0E2, 0x0F3,
    0x00F, 0x059, 0x0C6, 0x0F3, 0x00F, 0x010, 0x055, 0x0FC, 0x0F3, 0x00F, 0x059, 0x055, 0x0E8, 0x0F3, 0x00F, 0x05C,
    0x0C8, 0x0F3, 0x00F, 0x011, 0x066, 0x004, 0x0F3, 0x00F, 0x010, 0x065, 0x0F8, 0x0F3, 0x00F, 0x059, 0x065, 0x0E4,
    0x0F3, 0x00F, 0x011, 0x00E, 0x00F, 0x028, 0x0CA, 0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x0CE, 0x0F3, 0x00F,
    0x059, 0x0C7, 0x0F3, 0x00F, 0x059, 0x0E6, 0x0F3, 0x00F, 0x059, 0x0D7, 0x0F3, 0x00F, 0x05C, 0x0C8, 0x0F3, 0x00F,
    0x058, 0x0E2, 0x0F3, 0x00F, 0x011, 0x04E, 0x008, 0x0F3, 0x00F, 0x011, 0x066, 0x00C, 0x05E, 0x08B, 0x0E5, 0x05D,
    0x0C3,
};

const uint16_t kAngleVectors[] = {
    0x055, 0x08B, 0x0EC, 0x083, 0x0EC, 0x01C, 0x0F3, 0x00F, 0x010, 0x041, 0x004, 0x08D, 0x045, 0x0EC, 0x0F3, 0x00F,
    0x059, 0x005, 0x100, 0x100, 0x100, 0x100, 0x089, 0x045, 0x0F8, 0x08D, 0x045, 0x0E8, 0x056, 0x08B, 0x0F2, 0x089,
    0x045, 0x0F4, 0x0F3, 0x00F, 0x011, 0x045, 0x0FC, 0x0D9, 0x045, 0x0FC, 0x0D9, 0x0FB, 0x08B, 0x055, 0x0F8, 0x08B,
    0x045, 0x0F4, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x001, 0x08D, 0x045, 0x0F0, 0x0F3, 0x00F, 0x059,
    0x005, 0x100, 0x100, 0x100, 0x100, 0x089, 0x045, 0x0F8, 0x08D, 0x045, 0x0E4, 0x089, 0x045, 0x0FC, 0x0F3, 0x00F,
    0x011, 0x045, 0x0F4, 0x0D9, 0x045, 0x0F4, 0x0D9, 0x0FB, 0x08B, 0x055, 0x0F8, 0x08B, 0x045, 0x0FC, 0x0D9, 0x01A,
    0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x04D, 0x0F0, 0x00F, 0x028, 0x0C1, 0x0F3, 0x00F, 0x059, 0x04D, 0x0E8, 0x0F3,
    0x00F, 0x059, 0x045, 0x0EC, 0x0F3, 0x00F, 0x011, 0x04E, 0x004, 0x0F3, 0x00F, 0x011, 0x006, 0x0F3, 0x00F, 0x010,
    0x045, 0x0E4, 0x00F, 0x057, 0x005, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x011, 0x046, 0x008, 0x05E, 0x08B,
    0x0E5, 0x05D, 0x0C3,
};

const uint16_t kAngleIMatrix[] = {
    0x055, 0x08B, 0x0EC, 0x083, 0x0EC, 0x024, 0x0F3, 0x00F, 0x010, 0x041, 0x004, 0x08D, 0x045, 0x0EC, 0x0F3, 0x00F,
    0x010, 0x00D, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F4, 0x08D, 0x045, 0x0E8,
    0x056, 0x08B, 0x0F2, 0x089, 0x045, 0x0F0, 0x0F3, 0x00F, 0x011, 0x045, 0x0F8, 0x0D9, 0x045, 0x0F8, 0x0D9, 0x0FB,
    0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F0, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x001, 0x08D, 0x045,
    0x0FC, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F4, 0x08D, 0x045, 0x0E4, 0x089, 0x045, 0x0F8, 0x0F3, 0x00F,
    0x011, 0x045, 0x0F0, 0x0D9, 0x045, 0x0F0, 0x0D9, 0x0FB, 0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F8, 0x0D9, 0x01A,
    0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x041, 0x008, 0x08D, 0x045, 0x0DC, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045,
    0x0F4, 0x08D, 0x045, 0x0E0, 0x089, 0x045, 0x0F8, 0x0F3, 0x00F, 0x011, 0x045, 0x0F0, 0x0D9, 0x045, 0x0F0, 0x0D9,
    0x0FB, 0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F8, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x07D, 0x0EC,
    0x0F3, 0x00F, 0x010, 0x045, 0x0FC, 0x0F3, 0x00F, 0x010, 0x075, 0x0E8, 0x0F3, 0x00F, 0x010, 0x06D, 0x0E0, 0x0F3,
    0x00F, 0x010, 0x05D, 0x0E4, 0x00F, 0x028, 0x0D5, 0x0F3, 0x00F, 0x010, 0x065, 0x0DC, 0x0F3, 0x00F, 0x059, 0x0C7,
    0x0C7, 0x046, 0x00C, 0x000, 0x000, 0x000, 0x000, 0x0F3, 0x00F, 0x059, 0x0D3, 0x0C7, 0x046, 0x01C, 0x000, 0x000,
    0x000, 0x000, 0x0F3, 0x00F, 0x011, 0x006, 0x0F3, 0x00F, 0x010, 0x045, 0x0FC, 0x0F3, 0x00F, 0x059, 0x0C6, 0x00F,
    0x028, 0x0CA, 0x0C7, 0x046, 0x02C, 0x000, 0x000, 0x000, 0x000, 0x0F3, 0x00F, 0x059, 0x0CF, 0x0F3, 0x00F, 0x011,
    0x046, 0x004, 0x00F, 0x028, 0x0C3, 0x00F, 0x057, 0x005, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x011, 0x046,
    0x008, 0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x0C6, 0x0F3, 0x00F, 0x059, 0x0D6, 0x0F3, 0x00F, 0x05C, 0x0C8,
    0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x0C7, 0x0F3, 0x00F, 0x058, 0x0D0, 0x0F3, 0x00F, 0x011, 0x04E, 0x010,
    0x00F, 0x028, 0x0C5, 0x0F3, 0x00F, 0x059, 0x045, 0x0FC, 0x0F3, 0x00F, 0x011, 0x056, 0x014, 0x00F, 0x028, 0x0D4,
    0x0F3, 0x00F, 0x059, 0x065, 0x0FC, 0x0F3, 0x00F, 0x059, 0x0D3, 0x0F3, 0x00F, 0x011, 0x046, 0x018, 0x00F, 0x028,
    0x0C5, 0x0F3, 0x00F, 0x059, 0x0C6, 0x00F, 0x028, 0x0CA, 0x0F3, 0x00F, 0x059, 0x0EF, 0x0F3, 0x00F, 0x059, 0x0CF,
    0x0F3, 0x00F, 0x059, 0x0D6, 0x0F3, 0x00F, 0x058, 0x0C8, 0x0F3, 0x00F, 0x011, 0x066, 0x028, 0x0F3, 0x00F, 0x05C,
    0x0D5, 0x0F3, 0x00F, 0x011, 0x04E, 0x020, 0x0F3, 0x00F, 0x011, 0x056, 0x024, 0x05E, 0x08B, 0x0E5, 0x05D, 0x0C3,
};

const uint16_t kAngleVectors3[] = {
    0x055, 0x08B, 0x0EC, 0x083, 0x0EC, 0x024, 0x0F3, 0x00F, 0x010, 0x041, 0x004, 0x08D, 0x045, 0x0EC, 0x0F3, 0x00F,
    0x010, 0x00D, 0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F4, 0x08D, 0x045, 0x0E8,
    0x056, 0x08B, 0x0F2, 0x089, 0x045, 0x0F0, 0x0F3, 0x00F, 0x011, 0x045, 0x0F8, 0x0D9, 0x045, 0x0F8, 0x0D9, 0x0FB,
    0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F0, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x001, 0x08D, 0x045,
    0x0E4, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045, 0x0F4, 0x08D, 0x045, 0x0FC, 0x089, 0x045, 0x0F8, 0x0F3, 0x00F,
    0x011, 0x045, 0x0F0, 0x0D9, 0x045, 0x0F0, 0x0D9, 0x0FB, 0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F8, 0x0D9, 0x01A,
    0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x041, 0x008, 0x08D, 0x045, 0x0E0, 0x0F3, 0x00F, 0x059, 0x0C1, 0x089, 0x045,
    0x0F4, 0x08D, 0x045, 0x0DC, 0x089, 0x045, 0x0F8, 0x0F3, 0x00F, 0x011, 0x045, 0x0F0, 0x0D9, 0x045, 0x0F0, 0x0D9,
    0x0FB, 0x08B, 0x055, 0x0F4, 0x08B, 0x045, 0x0F8, 0x0D9, 0x01A, 0x0D9, 0x018, 0x0F3, 0x00F, 0x010, 0x06D, 0x0EC,
    0x0F3, 0x00F, 0x010, 0x075, 0x0E8, 0x0F3, 0x00F, 0x010, 0x07D, 0x0E4, 0x0F3, 0x00F, 0x010, 0x04D, 0x0FC, 0x085,
    0x0F6, 0x074, 0x026, 0x00F, 0x028, 0x0C7, 0x0F3, 0x00F, 0x059, 0x0C5, 0x0F3, 0x00F, 0x011, 0x006, 0x00F, 0x028,
    0x0C7, 0x0F3, 0x00F, 0x059, 0x0C6, 0x0F3, 0x00F, 0x011, 0x046, 0x004, 0x00F, 0x028, 0x0C1, 0x00F, 0x057, 0x005,
    0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x011, 0x046, 0x008, 0x08B, 0x045, 0x008, 0x0F3, 0x00F, 0x010, 0x05D,
    0x0E0, 0x0F3, 0x00F, 0x010, 0x065, 0x0DC, 0x05E, 0x085, 0x0C0, 0x074, 0x052, 0x00F, 0x028, 0x0D4, 0x0F3, 0x00F,
    0x059, 0x0D1, 0x00F, 0x028, 0x0CB, 0x0F3, 0x00F, 0x059, 0x0CE, 0x00F, 0x028, 0x0C2, 0x0F3, 0x00F, 0x059, 0x0D6,
    0x0F3, 0x00F, 0x059, 0x0C5, 0x0F3, 0x00F, 0x05C, 0x0C8, 0x00F, 0x028, 0x0C3, 0x0F3, 0x00F, 0x059, 0x005, 0x100,
    0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x059, 0x0C5, 0x0F3, 0x00F, 0x011, 0x008, 0x0F3, 0x00F, 0x010, 0x04D, 0x0FC,
    0x0F3, 0x00F, 0x05C, 0x0C2, 0x0F3, 0x00F, 0x011, 0x040, 0x004, 0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x005,
    0x100, 0x100, 0x100, 0x100, 0x0F3, 0x00F, 0x059, 0x0C7, 0x0F3, 0x00F, 0x011, 0x040, 0x008, 0x08B, 0x045, 0x00C,
    0x085, 0x0C0, 0x074, 0x037, 0x00F, 0x028, 0x0D3, 0x00F, 0x028, 0x0C4, 0x0F3, 0x00F, 0x059, 0x0D1, 0x0F3, 0x00F,
    0x059, 0x0C6, 0x00F, 0x028, 0x0CA, 0x0F3, 0x00F, 0x059, 0x0E5, 0x0F3, 0x00F, 0x059, 0x0CD, 0x0F3, 0x00F, 0x059,
    0x0D6, 0x0F3, 0x00F, 0x058, 0x0C8, 0x0F3, 0x00F, 0x059, 0x0DF, 0x0F3, 0x00F, 0x05C, 0x0D4, 0x0F3, 0x00F, 0x011,
    0x058, 0x008, 0x0F3, 0x00F, 0x011, 0x008, 0x0F3, 0x00F, 0x011, 0x050, 0x004, 0x08B, 0x0E5, 0x05D, 0x0C3,
};


bool s_done;

// What was written, so the benchmark can switch it off and on again with
// "setinfo cs_fast_sincos 0" and "1" (test only, and only while cs_bench is 1).
struct Site
{
    uint8_t *function = nullptr;
    LONG64 original = 0;
    LONG64 patched = 0;
};
Site s_sites[24];
int s_siteCount;
bool s_on = true;
DWORD s_lastPoll;
void *s_cvars;

// sin and cos of a float, rounded to float. |x| up to about a million.
__forceinline void SinCos(float angle, float *sinOut, float *cosOut)
{
    const double x = angle;
    if (!(std::fabs(x) < 1.0e6))
    {
        // NaN, infinity or a silly size: the slow and exact way.
        *sinOut = static_cast<float>(std::sin(x));
        *cosOut = static_cast<float>(std::cos(x));
        return;
    }
    // x = k * pi/2 + r, |r| <= pi/4. pi/2 in two parts so k * hi is exact.
    // k is rounded with the 1.5 * 2^52 trick (no floor call), and its low
    // bits, which pick the quarter turn, are read straight out of t.
    constexpr double kTwoOverPi = 0.63661977236758134308;
    constexpr double kPiOver2Hi = 1.5707963267341256e+00;
    constexpr double kPiOver2Lo = 6.0771005065061922e-11;
    constexpr double kRound = 6755399441055744.0;
    const double t = x * kTwoOverPi + kRound;
    const double k = t - kRound;
    int64_t bits;
    memcpy(&bits, &t, 8);
    const int q = static_cast<int>(bits);
    const double r = (x - k * kPiOver2Hi) - k * kPiOver2Lo;
    const double r2 = r * r;
    // Taylor series, far past what a float can show (error under 1e-13).
    const double s = r + r * r2 *
        (-1.0 / 6.0 + r2 * (1.0 / 120.0 + r2 * (-1.0 / 5040.0 + r2 * (1.0 / 362880.0 +
        r2 * (-1.0 / 39916800.0 + r2 * (1.0 / 6227020800.0 + r2 * (-1.0 / 1307674368000.0)))))));
    const double c = 1.0 + r2 *
        (-0.5 + r2 * (1.0 / 24.0 + r2 * (-1.0 / 720.0 + r2 * (1.0 / 40320.0 + r2 * (-1.0 / 3628800.0 +
        r2 * (1.0 / 479001600.0 + r2 * (-1.0 / 87178291200.0)))))));
    // The quarter turn without branches: q 0 (s, c), 1 (c, -s), 2 (-s, -c), 3 (-c, s).
    static const double kSign[2] = { 1.0, -1.0 };
    const double sc[2] = { s, c };
    *sinOut = static_cast<float>(sc[q & 1] * kSign[(q >> 1) & 1]);
    *cosOut = static_cast<float>(sc[(q + 1) & 1] * kSign[((q + 1) >> 1) & 1]);
}

// The same sums as the game's AngleQuaternion, in the same order.
void __fastcall FastAngleQuaternion(const float *angles, float *out)
{
    float sr, cr, sy, cy, sp, cp;
    SinCos(angles[2] * 0.5f, &sr, &cr);
    SinCos(angles[1] * 0.5f, &sy, &cy);
    SinCos(angles[0] * 0.5f, &sp, &cp);
    const float spcy = sp * cy;
    const float cpsy = cp * sy;
    const float y = spcy * sr + cpsy * cr;
    const float x = spcy * cr - cpsy * sr;
    out[1] = y;
    out[0] = x;
    const float spsy = sp * sy;
    const float cpcy = cp * cy;
    out[2] = cpcy * sr - spsy * cr;
    out[3] = spsy * sr + cpcy * cr;
}

// The same sums as the game's AngleMatrix, in the same order.
void __fastcall FastAngleMatrix(const float *angles, float *m)
{
    constexpr float kDegToRad = 0.0174532924f; // 0x3C8EFA35, the game's own constant
    float sy, cy, sp, cp, sr, cr;
    SinCos(angles[1] * kDegToRad, &sy, &cy);
    SinCos(angles[0] * kDegToRad, &sp, &cp);
    SinCos(angles[2] * kDegToRad, &sr, &cr);
    m[0] = cp * cy;
    m[3] = 0.0f;
    const float srsp = sr * sp;
    m[7] = 0.0f;
    m[4] = cp * sy;
    m[11] = 0.0f;
    m[8] = -sp;
    m[1] = srsp * cy - cr * sy;
    m[5] = srsp * sy + cr * cy;
    m[9] = sr * cp;
    const float crsp = cr * sp;
    m[10] = cr * cp;
    m[2] = crsp * cy + sr * sy;
    m[6] = crsp * sy - sr * cy;
}

// The same sums as the game's AngleQuaternion for degrees, in the same order.
void __fastcall FastAngleQuaternionDeg(const float *angles, float *out)
{
    constexpr float kHalfDegToRad = 0.00872664619f; // 0x3C0EFA35, the game's own constant
    float sy, cy, sp, cp, sr, cr;
    SinCos(angles[1] * kHalfDegToRad, &sy, &cy);
    SinCos(angles[0] * kHalfDegToRad, &sp, &cp);
    SinCos(angles[2] * kHalfDegToRad, &sr, &cr);
    const float srcp = sr * cp;
    const float crsp = cr * sp;
    const float y = srcp * sy + crsp * cy;
    const float x = srcp * cy - crsp * sy;
    out[1] = y;
    out[0] = x;
    const float crcp = cr * cp;
    const float srsp = sr * sp;
    out[2] = crcp * sy - srsp * cy;
    out[3] = srsp * sy + crcp * cy;
}

// The same sums as the game's AngleVectors (forward only).
void __fastcall FastAngleVectors(const float *angles, float *forward)
{
    constexpr float kDegToRad = 0.0174532924f;
    float sy, cy, sp, cp;
    SinCos(angles[1] * kDegToRad, &sy, &cy);
    SinCos(angles[0] * kDegToRad, &sp, &cp);
    forward[1] = cp * sy;
    forward[0] = cp * cy;
    forward[2] = -sp;
}

// The same sums as the game's AngleIMatrix (the matrix turned over).
void __fastcall FastAngleIMatrix(const float *angles, float *m)
{
    constexpr float kDegToRad = 0.0174532924f;
    float sy, cy, sp, cp, sr, cr;
    SinCos(angles[1] * kDegToRad, &sy, &cy);
    SinCos(angles[0] * kDegToRad, &sp, &cp);
    SinCos(angles[2] * kDegToRad, &sr, &cr);
    m[0] = cp * cy;
    m[3] = 0.0f;
    const float srsp = sr * sp;
    m[7] = 0.0f;
    m[1] = cp * sy;
    m[11] = 0.0f;
    m[2] = -sp;
    m[4] = srsp * cy - cr * sy;
    m[5] = srsp * sy + cr * cy;
    m[6] = sr * cp;
    const float crsp = cr * sp;
    m[10] = cr * cp;
    m[8] = crsp * cy + sr * sy;
    m[9] = crsp * sy - sr * cy;
}

// The same sums as the game's AngleVectors with forward, right and up.
void __cdecl FastAngleVectors3(const float *angles, float *forward, float *right, float *up)
{
    constexpr float kDegToRad = 0.0174532924f;
    float sy, cy, sp, cp, sr, cr;
    SinCos(angles[1] * kDegToRad, &sy, &cy);
    SinCos(angles[0] * kDegToRad, &sp, &cp);
    SinCos(angles[2] * kDegToRad, &sr, &cr);
    if (forward)
    {
        forward[0] = cp * cy;
        forward[1] = cp * sy;
        forward[2] = -sp;
    }
    if (right)
    {
        const float srsp = sr * sp;
        right[0] = cr * sy - srsp * cy;
        right[1] = (cr * -1.0f) * cy - srsp * sy;
        right[2] = (sr * -1.0f) * cp;
    }
    if (up)
    {
        const float crsp = cr * sp;
        up[0] = crsp * cy + sr * sy;
        up[2] = cr * cp;
        up[1] = crsp * sy - sr * cy;
    }
}

// WHY EVERY REPLACEMENT GOES THROUGH A THUNK (3 Dec 2026, after a crash).
// client.dll was built with whole-program optimisation, and its callers know
// which registers these functions leave alone: MatrixAngles never touches
// eax, ecx or edx, and one caller reads ecx straight after the call
// expecting the matrix pointer still to be there. A normal C++ function is
// allowed to change eax, ecx, edx and the xmm registers, so the first
// MatrixAngles replacement crashed the game. Each thunk below keeps every one
// of those registers as it was (the arguments arrive in ecx and edx and are
// passed straight on), so to the game the replacement behaves exactly like
// the original apart from being faster.
void *s_ThunkAngleQuaternionImpl = reinterpret_cast<void *>(&FastAngleQuaternion);
// Hands the engine's call over to our faster AngleQuaternion with the arguments
// where C++ expects them.
__declspec(naked) void ThunkAngleQuaternion()
{
    __asm
    {
        push eax
        push ecx
        push edx
        sub esp, 128
        movdqu xmmword ptr [esp], xmm0
        movdqu xmmword ptr [esp + 16], xmm1
        movdqu xmmword ptr [esp + 32], xmm2
        movdqu xmmword ptr [esp + 48], xmm3
        movdqu xmmword ptr [esp + 64], xmm4
        movdqu xmmword ptr [esp + 80], xmm5
        movdqu xmmword ptr [esp + 96], xmm6
        movdqu xmmword ptr [esp + 112], xmm7
        call dword ptr [s_ThunkAngleQuaternionImpl]   // ecx and edx still hold the game's arguments
        movdqu xmm0, xmmword ptr [esp]
        movdqu xmm1, xmmword ptr [esp + 16]
        movdqu xmm2, xmmword ptr [esp + 32]
        movdqu xmm3, xmmword ptr [esp + 48]
        movdqu xmm4, xmmword ptr [esp + 64]
        movdqu xmm5, xmmword ptr [esp + 80]
        movdqu xmm6, xmmword ptr [esp + 96]
        movdqu xmm7, xmmword ptr [esp + 112]
        add esp, 128
        pop edx
        pop ecx
        pop eax
        ret
    }
}

void *s_ThunkAngleMatrixImpl = reinterpret_cast<void *>(&FastAngleMatrix);
// Hands the engine's call over to our faster AngleMatrix.
__declspec(naked) void ThunkAngleMatrix()
{
    __asm
    {
        push eax
        push ecx
        push edx
        sub esp, 128
        movdqu xmmword ptr [esp], xmm0
        movdqu xmmword ptr [esp + 16], xmm1
        movdqu xmmword ptr [esp + 32], xmm2
        movdqu xmmword ptr [esp + 48], xmm3
        movdqu xmmword ptr [esp + 64], xmm4
        movdqu xmmword ptr [esp + 80], xmm5
        movdqu xmmword ptr [esp + 96], xmm6
        movdqu xmmword ptr [esp + 112], xmm7
        call dword ptr [s_ThunkAngleMatrixImpl]   // ecx and edx still hold the game's arguments
        movdqu xmm0, xmmword ptr [esp]
        movdqu xmm1, xmmword ptr [esp + 16]
        movdqu xmm2, xmmword ptr [esp + 32]
        movdqu xmm3, xmmword ptr [esp + 48]
        movdqu xmm4, xmmword ptr [esp + 64]
        movdqu xmm5, xmmword ptr [esp + 80]
        movdqu xmm6, xmmword ptr [esp + 96]
        movdqu xmm7, xmmword ptr [esp + 112]
        add esp, 128
        pop edx
        pop ecx
        pop eax
        ret
    }
}

void *s_ThunkAngleQuaternionDegImpl = reinterpret_cast<void *>(&FastAngleQuaternionDeg);
// Hands the engine's call over to our faster AngleQuaternion that takes degrees.
__declspec(naked) void ThunkAngleQuaternionDeg()
{
    __asm
    {
        push eax
        push ecx
        push edx
        sub esp, 128
        movdqu xmmword ptr [esp], xmm0
        movdqu xmmword ptr [esp + 16], xmm1
        movdqu xmmword ptr [esp + 32], xmm2
        movdqu xmmword ptr [esp + 48], xmm3
        movdqu xmmword ptr [esp + 64], xmm4
        movdqu xmmword ptr [esp + 80], xmm5
        movdqu xmmword ptr [esp + 96], xmm6
        movdqu xmmword ptr [esp + 112], xmm7
        call dword ptr [s_ThunkAngleQuaternionDegImpl]   // ecx and edx still hold the game's arguments
        movdqu xmm0, xmmword ptr [esp]
        movdqu xmm1, xmmword ptr [esp + 16]
        movdqu xmm2, xmmword ptr [esp + 32]
        movdqu xmm3, xmmword ptr [esp + 48]
        movdqu xmm4, xmmword ptr [esp + 64]
        movdqu xmm5, xmmword ptr [esp + 80]
        movdqu xmm6, xmmword ptr [esp + 96]
        movdqu xmm7, xmmword ptr [esp + 112]
        add esp, 128
        pop edx
        pop ecx
        pop eax
        ret
    }
}

void *s_ThunkAngleVectorsImpl = reinterpret_cast<void *>(&FastAngleVectors);
// Hands the engine's call over to our faster AngleVectors.
__declspec(naked) void ThunkAngleVectors()
{
    __asm
    {
        push eax
        push ecx
        push edx
        sub esp, 128
        movdqu xmmword ptr [esp], xmm0
        movdqu xmmword ptr [esp + 16], xmm1
        movdqu xmmword ptr [esp + 32], xmm2
        movdqu xmmword ptr [esp + 48], xmm3
        movdqu xmmword ptr [esp + 64], xmm4
        movdqu xmmword ptr [esp + 80], xmm5
        movdqu xmmword ptr [esp + 96], xmm6
        movdqu xmmword ptr [esp + 112], xmm7
        call dword ptr [s_ThunkAngleVectorsImpl]   // ecx and edx still hold the game's arguments
        movdqu xmm0, xmmword ptr [esp]
        movdqu xmm1, xmmword ptr [esp + 16]
        movdqu xmm2, xmmword ptr [esp + 32]
        movdqu xmm3, xmmword ptr [esp + 48]
        movdqu xmm4, xmmword ptr [esp + 64]
        movdqu xmm5, xmmword ptr [esp + 80]
        movdqu xmm6, xmmword ptr [esp + 96]
        movdqu xmm7, xmmword ptr [esp + 112]
        add esp, 128
        pop edx
        pop ecx
        pop eax
        ret
    }
}

void *s_ThunkAngleIMatrixImpl = reinterpret_cast<void *>(&FastAngleIMatrix);
// Hands the engine's call over to our faster AngleIMatrix.
__declspec(naked) void ThunkAngleIMatrix()
{
    __asm
    {
        push eax
        push ecx
        push edx
        sub esp, 128
        movdqu xmmword ptr [esp], xmm0
        movdqu xmmword ptr [esp + 16], xmm1
        movdqu xmmword ptr [esp + 32], xmm2
        movdqu xmmword ptr [esp + 48], xmm3
        movdqu xmmword ptr [esp + 64], xmm4
        movdqu xmmword ptr [esp + 80], xmm5
        movdqu xmmword ptr [esp + 96], xmm6
        movdqu xmmword ptr [esp + 112], xmm7
        call dword ptr [s_ThunkAngleIMatrixImpl]   // ecx and edx still hold the game's arguments
        movdqu xmm0, xmmword ptr [esp]
        movdqu xmm1, xmmword ptr [esp + 16]
        movdqu xmm2, xmmword ptr [esp + 32]
        movdqu xmm3, xmmword ptr [esp + 48]
        movdqu xmm4, xmmword ptr [esp + 64]
        movdqu xmm5, xmmword ptr [esp + 80]
        movdqu xmm6, xmmword ptr [esp + 96]
        movdqu xmm7, xmmword ptr [esp + 112]
        add esp, 128
        pop edx
        pop ecx
        pop eax
        ret
    }
}


// The three-vector AngleVectors: the same, with right and up passed on from
// the caller's stack (12 bytes of pushed registers and 128 of xmm above them).
void *s_vectors3 = reinterpret_cast<void *>(&FastAngleVectors3);

// Hands the engine's call over to our faster AngleVectors with three outputs.
__declspec(naked) void FastAngleVectors3Thunk()
{
    __asm
    {
        push eax
        push ecx
        push edx
        sub esp, 128
        movdqu xmmword ptr [esp], xmm0
        movdqu xmmword ptr [esp + 16], xmm1
        movdqu xmmword ptr [esp + 32], xmm2
        movdqu xmmword ptr [esp + 48], xmm3
        movdqu xmmword ptr [esp + 64], xmm4
        movdqu xmmword ptr [esp + 80], xmm5
        movdqu xmmword ptr [esp + 96], xmm6
        movdqu xmmword ptr [esp + 112], xmm7
        push dword ptr [esp + 148]  // up
        push dword ptr [esp + 148]  // right (one push further down now)
        push edx                    // forward
        push ecx                    // angles
        call dword ptr [s_vectors3]
        add esp, 16
        movdqu xmm0, xmmword ptr [esp]
        movdqu xmm1, xmmword ptr [esp + 16]
        movdqu xmm2, xmmword ptr [esp + 32]
        movdqu xmm3, xmmword ptr [esp + 48]
        movdqu xmm4, xmmword ptr [esp + 64]
        movdqu xmm5, xmmword ptr [esp + 80]
        movdqu xmm6, xmmword ptr [esp + 96]
        movdqu xmm7, xmmword ptr [esp + 112]
        add esp, 128
        pop edx
        pop ecx
        pop eax
        ret
    }
}

// Calls a function of that shape from C++, for the check below.
void CallVectors3(void *function, const float *angles, float *forward, float *right, float *up)
{
    __asm
    {
        mov ecx, angles
        mov edx, forward
        push up
        push right
        call function
        add esp, 8
    }
}

using MathFn = void(__fastcall *)(const float *, float *);

// Finds where the code part of a loaded DLL starts and ends.
bool CodeRange(HMODULE module, uint8_t *&begin, uint8_t *&end)
{
    const uint8_t *base = reinterpret_cast<const uint8_t *>(module);
    const IMAGE_DOS_HEADER *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return false;
    }
    const IMAGE_NT_HEADERS *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
    {
        return false;
    }
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, section++)
    {
        if (memcmp(section->Name, ".text", 5) == 0)
        {
            begin = const_cast<uint8_t *>(base) + section->VirtualAddress;
            end = begin + section->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

// Looks for a pattern of bytes in the code. Only counts when it is there exactly
// once.
uint8_t *FindOnce(uint8_t *begin, uint8_t *end, const uint16_t *pattern, size_t length)
{
    uint8_t *found = nullptr;
    for (uint8_t *at = begin; at + length <= end; at++)
    {
        if (*at != pattern[0])
        {
            continue;
        }
        size_t i = 1;
        while (i < length && (pattern[i] == 0x100 || at[i] == pattern[i]))
        {
            i++;
        }
        if (i < length)
        {
            continue;
        }
        if (found)
        {
            return nullptr; // twice: not the build this was written for
        }
        found = at;
    }
    return found;
}

// How far apart two floats are, in steps of a float.
uint32_t Steps(float a, float b)
{
    int32_t ia, ib;
    memcpy(&ia, &a, 4);
    memcpy(&ib, &b, 4);
    if (ia < 0)
    {
        ia = static_cast<int32_t>(0x80000000u - static_cast<uint32_t>(ia));
    }
    if (ib < 0)
    {
        ib = static_cast<int32_t>(0x80000000u - static_cast<uint32_t>(ib));
    }
    const int64_t d = static_cast<int64_t>(ia) - ib;
    return static_cast<uint32_t>(d < 0 ? -d : d);
}

// Compares a replacement with the game's own function on many angles.
// Returns false if any result is more than one float step away.
bool Check(MathFn game, MathFn ours, int outputs, float range, uint32_t &differentOut, uint32_t &worstOut)
{
    uint32_t seed = 12345;
    uint32_t different = 0, worst = 0;
    for (int n = 0; n < 20000; n++)
    {
        float angles[3];
        for (float &a : angles)
        {
            seed = seed * 1664525u + 1013904223u;
            a = (static_cast<float>(seed >> 8) / 16777216.0f * 2.0f - 1.0f) * range;
        }
        if (n < 8)
        {
            // and the exact corners: 0, 90, 180 and so on
            for (int i = 0; i < 3; i++)
            {
                angles[i] = static_cast<float>((n + i) % 5) * range * 0.25f;
            }
        }
        float a[12], b[12];
        game(angles, a);
        ours(angles, b);
        for (int i = 0; i < outputs; i++)
        {
            const uint32_t steps = Steps(a[i], b[i]);
            if (steps)
            {
                different++;
                worst = steps > worst ? steps : worst;
            }
        }
    }
    differentOut = different;
    worstOut = worst;
    return worst <= 1;
}

double TimePerCall(MathFn fn)
{
    LARGE_INTEGER frequency, start, stop;
    QueryPerformanceFrequency(&frequency);
    float angles[3] = { 12.5f, -37.25f, 3.0f };
    float out[12];
    QueryPerformanceCounter(&start);
    for (int n = 0; n < 200000; n++)
    {
        angles[1] += 0.37f;
        fn(angles, out);
    }
    QueryPerformanceCounter(&stop);
    return static_cast<double>(stop.QuadPart - start.QuadPart) * 1.0e9 / frequency.QuadPart / 200000.0;
}

// Swaps one aligned 8-byte block of code from `from` to `to`.
bool Swap8(uint8_t *function, LONG64 from, LONG64 to)
{
    DWORD oldProtect;
    if (!VirtualProtect(function, 8, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    volatile LONG64 *slot = reinterpret_cast<volatile LONG64 *>(function);
    InterlockedCompareExchange64(slot, to, from);
    VirtualProtect(function, 8, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), function, 8);
    return *slot == to;
}

// A 5-byte jump at the start of `function`, written in one 8-byte write.
bool JumpTo(uint8_t *function, const void *to)
{
    if (reinterpret_cast<uintptr_t>(function) & 7)
    {
        return false;
    }
    DWORD oldProtect;
    if (!VirtualProtect(function, 8, PAGE_EXECUTE_READWRITE, &oldProtect))
    {
        return false;
    }
    volatile LONG64 *slot = reinterpret_cast<volatile LONG64 *>(function);
    LONG64 old = *slot;
    uint8_t bytes[8];
    memcpy(bytes, &old, 8);
    bytes[0] = 0xE9;
    const int32_t relative = static_cast<int32_t>(static_cast<const uint8_t *>(to) - (function + 5));
    memcpy(bytes + 1, &relative, 4);
    LONG64 replacement;
    memcpy(&replacement, bytes, 8);
    InterlockedCompareExchange64(slot, replacement, old);
    VirtualProtect(function, 8, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), function, 8);
    if (*slot != replacement)
    {
        return false;
    }
    if (s_siteCount < 24)
    {
        s_sites[s_siteCount].function = function;
        s_sites[s_siteCount].original = old;
        s_sites[s_siteCount].patched = replacement;
        s_siteCount++;
    }
    return true;
}

// The first character of a cvar's text, or 0. ConVar name at 12, m_pParent
// at 28, the parent's text at 36 (the 32-bit CS:GO ConVar).
char CvarFirstChar(const char *name)
{
    if (!s_cvars)
    {
        HMODULE vstdlib = GetModuleHandleA("vstdlib.dll");
        using CreateInterfaceFn = void *(*)(const char *, int *);
        auto factory = vstdlib ? reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(vstdlib, "CreateInterface")))
                               : nullptr;
        s_cvars = factory ? factory("VEngineCvar007", nullptr) : nullptr;
        if (!s_cvars)
        {
            return 0;
        }
    }
    using FindVarFn = void *(__thiscall *)(void *, const char *);
    FindVarFn findVar = *reinterpret_cast<FindVarFn *>(*reinterpret_cast<uint8_t **>(s_cvars) + 16 * 4);
    uint8_t *var = static_cast<uint8_t *>(findVar(s_cvars, name));
    if (!var)
    {
        return 0;
    }
    __try
    {
        const char *actual = *reinterpret_cast<const char *const *>(var + 12);
        if (!actual || strcmp(actual, name) != 0)
        {
            return 0;
        }
        const uint8_t *parent = *reinterpret_cast<const uint8_t *const *>(var + 28);
        const char *text = parent ? *reinterpret_cast<const char *const *>(parent + 36) : nullptr;
        return text ? text[0] : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

// Watches the console switch cs_fast_sincos and swaps between our versions and
// the engine's.
void PollSwitch()
{
    const DWORD now = GetTickCount();
    if (now - s_lastPoll < 200)
    {
        return;
    }
    s_lastPoll = now;
    const bool want = CvarFirstChar("cs_bench") != '1' || CvarFirstChar("cs_fast_sincos") != '0';
    if (want == s_on)
    {
        return;
    }
    bool all = true;
    for (int i = 0; i < s_siteCount; i++)
    {
        const Site &site = s_sites[i];
        all = Swap8(site.function, want ? site.original : site.patched, want ? site.patched : site.original) && all;
    }
    s_on = want;
    Platform::Print("fast sincos: switched %s (cs_fast_sincos)%s\n", want ? "on" : "off", all ? "" : ", not every site");
}

const char *s_module = "client.dll"; // the file being looked at, for the log

// Puts one of our faster maths functions in place of the engine's, after
// checking the bytes there are the ones we know.
void Install(const char *name, uint8_t *begin, uint8_t *end, const uint16_t *pattern, size_t length, MathFn ours,
    int outputs, float range)
{
    uint8_t *function = FindOnce(begin, end, pattern, length);
    if (!function)
    {
        // engine.dll and server.dll do not have every one of them; only
        // client.dll missing one is worth a line.
        if (strcmp(s_module, "client.dll") == 0)
        {
            Platform::Print("fast sincos: %s not found in this client.dll; left as it is\n", name);
        }
        return;
    }
    MathFn game = reinterpret_cast<MathFn>(function);
    uint32_t different = 0, worst = 0;
    if (!Check(game, ours, outputs, range, different, worst))
    {
        Platform::Print("fast sincos: %s check failed (%u results differ, worst by %u steps); left as it is\n",
            name, different, worst);
        return;
    }
    const double gameNs = TimePerCall(game);
    const double ourNs = TimePerCall(ours);
    if (!JumpTo(function, reinterpret_cast<const void *>(ours)))
    {
        Platform::Print("fast sincos: %s could not be changed; left as it is\n", name);
        return;
    }
    Platform::Print("fast sincos: %s %s replaced (%.1f ns a call, was %.1f ns; %u of %d results one float step "
                    "away, the rest identical)\n",
        s_module, name, ourNs, gameNs, different, 20000 * outputs);
}

// The three-vector AngleVectors: checked through CallVectors3, with each of
// the three outputs left out in turn as the game sometimes does.
void InstallVectors3(uint8_t *begin, uint8_t *end)
{
    uint8_t *function = FindOnce(begin, end, kAngleVectors3, sizeof(kAngleVectors3) / sizeof(kAngleVectors3[0]));
    if (!function)
    {
        if (strcmp(s_module, "client.dll") == 0)
        {
            Platform::Print("fast sincos: AngleVectors (three) not found in this client.dll; left as it is\n");
        }
        return;
    }
    uint32_t seed = 777, different = 0, worst = 0;
    for (int n = 0; n < 20000; n++)
    {
        float angles[3];
        for (float &a : angles)
        {
            seed = seed * 1664525u + 1013904223u;
            a = (static_cast<float>(seed >> 8) / 16777216.0f * 2.0f - 1.0f) * 360.0f;
        }
        float a[9] = {}, b[9] = {};
        const int skip = n % 4; // 0: all three; 1, 2, 3: that one left out
        CallVectors3(function, angles, skip == 1 ? nullptr : a, skip == 2 ? nullptr : a + 3, skip == 3 ? nullptr : a + 6);
        CallVectors3(reinterpret_cast<void *>(&FastAngleVectors3Thunk), angles, skip == 1 ? nullptr : b,
            skip == 2 ? nullptr : b + 3, skip == 3 ? nullptr : b + 6);
        for (int i = 0; i < 9; i++)
        {
            const uint32_t steps = Steps(a[i], b[i]);
            if (steps)
            {
                different++;
                worst = steps > worst ? steps : worst;
            }
        }
    }
    if (worst > 1)
    {
        Platform::Print("fast sincos: AngleVectors (three) check failed (%u results differ, worst by %u steps); left as it is\n",
            different, worst);
        return;
    }
    if (!JumpTo(function, reinterpret_cast<const void *>(&FastAngleVectors3Thunk)))
    {
        Platform::Print("fast sincos: AngleVectors (three) could not be changed; left as it is\n");
        return;
    }
    Platform::Print("fast sincos: %s AngleVectors (three) replaced (%u of 180000 results one float step away, the rest identical)\n",
        s_module, different);
}

// The same maths functions are compiled, byte for byte, into engine.dll and
// server.dll as well (server.dll runs the bots and the local server in bot
// matches, warm-ups and practice), so each of those gets the same treatment
// when it is loaded. A file loaded again at another address is done again.
struct Module
{
    const char *name;
    HMODULE done;
};
Module s_modules[] = { { "client.dll", nullptr }, { "engine.dll", nullptr }, { "server.dll", nullptr } };
bool s_off;
DWORD s_lastModuleLook;

// Puts all the faster maths functions into one DLL.
void InstallAll(const char *name, HMODULE module)
{
    uint8_t *begin = nullptr, *end = nullptr;
    if (!CodeRange(module, begin, end))
    {
        return;
    }
    s_module = name;
    Install("AngleQuaternion", begin, end, kAngleQuaternion, sizeof(kAngleQuaternion) / sizeof(kAngleQuaternion[0]),
        reinterpret_cast<MathFn>(&ThunkAngleQuaternion), 4, 3.14159265f);
    Install("AngleMatrix", begin, end, kAngleMatrix, sizeof(kAngleMatrix) / sizeof(kAngleMatrix[0]),
        reinterpret_cast<MathFn>(&ThunkAngleMatrix), 12, 360.0f);
    Install("AngleQuaternion (degrees)", begin, end, kAngleQuaternionDeg,
        sizeof(kAngleQuaternionDeg) / sizeof(kAngleQuaternionDeg[0]), reinterpret_cast<MathFn>(&ThunkAngleQuaternionDeg), 4, 360.0f);
    Install("AngleVectors", begin, end, kAngleVectors, sizeof(kAngleVectors) / sizeof(kAngleVectors[0]),
        reinterpret_cast<MathFn>(&ThunkAngleVectors), 3, 360.0f);
    Install("AngleIMatrix", begin, end, kAngleIMatrix, sizeof(kAngleIMatrix) / sizeof(kAngleIMatrix[0]),
        reinterpret_cast<MathFn>(&ThunkAngleIMatrix), 12, 360.0f);
    InstallVectors3(begin, end);
}

} // namespace

// Called every tick: looks for newly loaded game DLLs once a second and patches
// them.
void Update()
{
    if (s_off)
    {
        return;
    }
    if (s_siteCount)
    {
        PollSwitch();
    }
    // Looks for newly loaded files once a second (one GetModuleHandle each).
    const DWORD now = GetTickCount();
    if (s_done && now - s_lastModuleLook < 1000)
    {
        return;
    }
    s_lastModuleLook = now;
    if (!s_done)
    {
        if (!GetModuleHandleA("client.dll"))
        {
            return;
        }
        s_done = true;
        if (!GetConfig().FastSinCos())
        {
            Platform::Print("fast sincos: off (\"fast_sincos\" \"0\")\n");
            s_off = true;
            return;
        }
    }
    for (Module &module : s_modules)
    {
        HMODULE handle = GetModuleHandleA(module.name);
        if (handle && handle != module.done)
        {
            if (module.done)
            {
                // Loaded again somewhere else: forget the old file's sites.
                int kept = 0;
                for (int i = 0; i < s_siteCount; i++)
                {
                    const uintptr_t at = reinterpret_cast<uintptr_t>(s_sites[i].function);
                    const uintptr_t base = reinterpret_cast<uintptr_t>(module.done);
                    if (at >= base && at < base + 0x4000000)
                    {
                        continue;
                    }
                    s_sites[kept++] = s_sites[i];
                }
                s_siteCount = kept;
            }
            module.done = handle;
            InstallAll(module.name, handle);
        }
    }
}

} // namespace ClientFastSinCos

#else

namespace ClientFastSinCos
{
void Update()
{
}
} // namespace ClientFastSinCos

#endif
