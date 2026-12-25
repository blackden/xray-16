///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
/**
 *	Contains FPU related code.
 *	\file		IceFPU.h
 *	\author		Pierre Terdiman
 *	\date		April, 4, 2000
 */
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Include Guard
#ifndef __ICEFPU_H__
#define __ICEFPU_H__

#include <bit>
#include <cstring>
#include <utility>

#define SIGN_BITMASK 0x80000000

inline_ udword IR_bits(float x) noexcept
{
    udword bits = 0;
    std::memcpy(&bits, &x, sizeof(bits));
    return bits;
}

inline_ sdword SIR_bits(float x) noexcept
{
    sdword bits = 0;
    std::memcpy(&bits, &x, sizeof(bits));
    return bits;
}

inline_ float FR_bits(udword x) noexcept
{
    float val = 0.0f;
    std::memcpy(&val, &x, sizeof(val));
    return val;
}

inline_ void WriteFloatBits(float& dst, udword bits) noexcept
{
    std::memcpy(&dst, &bits, sizeof(dst));
}

//! Integer representation of a floating-point value.
#define IR(x) IR_bits(x)

//! Signed integer representation of a floating-point value.
#define SIR(x) SIR_bits(x)

//! Absolute integer representation of a floating-point value
#define AIR(x) (IR_bits(x) & 0x7fffffff)

//! Floating-point representation of an integer value.
#define FR(x) FR_bits(x)

//! Integer-based comparison of a floating point value.
//! Don't use it blindly, it can be faster or slower than the FPU comparison, depends on the context.
#define IS_NEGATIVE_FLOAT(x) (IR(x) & 0x80000000)

//! Fast fabs for floating-point values. It just clears the sign bit.
//! Don't use it blindy, it can be faster or slower than the FPU comparison, depends on the context.
inline_ float FastFabs(float x)
{
    udword FloatBits = IR_bits(x) & 0x7fffffff;
    return FR_bits(FloatBits);
}

//! Saturates positive to zero.
inline_ float fsat(float f)
{
    udword y = IR_bits(f) & ~static_cast<udword>(SIR_bits(f) >> 31);
    return FR_bits(y);
}

//! Computes 1.0f / sqrtf(x).
inline_ float frsqrt(float f)
{
    float x = f * 0.5f;
    udword y = 0x5f3759df - (IR_bits(f) >> 1);
    float fy = FR_bits(y);
    // Iteration...
    fy = fy * (1.5f - (x * fy * fy));
    // Result
    return fy;
}

//! Computes 1.0f / sqrtf(x). Comes from NVIDIA.
inline_ float InvSqrt(const float& x)
{
    udword tmp = (udword(IEEE_1_0 << 1) + IEEE_1_0 - IR_bits(x)) >> 1;
    float y = FR_bits(tmp);
    return y * (1.47f - 0.47f * x * y * y);
}

//! Computes 1.0f / sqrtf(x). Comes from Quake3. Looks like the first one I had above.
//! See http://www.magic-software.com/3DGEDInvSqrt.html
inline_ float RSqrt(float number)
{
    sdword i;
    float x2, y;
    const float threehalfs = 1.5f;

    x2 = number * 0.5f;
    y = number;
    i = SIR_bits(y);
    i = 0x5f3759df - (i >> 1);
    y = FR_bits(static_cast<udword>(i));
    y = y * (threehalfs - (x2 * y * y));

    return y;
}

//! TO BE DOCUMENTED
inline_ float fsqrt(float f)
{
    udword y = static_cast<udword>((SIR_bits(f) - 0x3f800000) >> 1) + 0x3f800000;
    // Iteration...?
    // (float&)y = (3.0f - ((float&)y * (float&)y) / f) * (float&)y * 0.5f;
    // Result
    return FR_bits(y);
}

//! Returns the float ranged espilon value.
inline_ float fepsilon(float f)
{
    udword b = IR_bits(f) & 0xff800000;
    udword a = b | 0x00000001;
    // Result
    return FR_bits(a) - FR_bits(b);
}

//! Is the float valid ?
inline_ bool IsNAN(float value) { return (IR_bits(value) & 0x7f800000) == 0x7f800000; }
#define NaN(value) (!(((value) >= 0) || ((value) < 0)))

/*
    //! FPU precision setting function.
    inline_ void SetFPU()
    {
        // This function evaluates whether the floating-point
        // control word is set to single precision/round to nearest/
        // exceptions disabled. If these conditions don't hold, the
        // function changes the control word to set them and returns
        // TRUE, putting the old control word value in the passback
        // location pointed to by pwOldCW.
        {
            uword wTemp, wSave;

            __asm fstcw wSave
            if (wSave & 0x300 ||            // Not single mode
                0x3f != (wSave & 0x3f) ||   // Exceptions enabled
                wSave & 0xC00)              // Not round to nearest mode
            {
                __asm
                {
                    mov ax, wSave
                    and ax, not 300h    ;; single mode
                    or  ax, 3fh         ;; disable all exceptions
                    and ax, not 0xC00   ;; round to nearest mode
                    mov wTemp, ax
                    fldcw   wTemp
                }
            }
        }
    }
*/
//! This function computes the slowest possible floating-point value (you can also directly use FLT_EPSILON)
inline_ float ComputeFloatEpsilon()
{
    float f = 1.0f;
    WriteFloatBits(f, IR_bits(f) ^ 1u);
    return f - 1.0f; // You can check it's the same as FLT_EPSILON
}

inline_ bool IsFloatZero(float x, float epsilon = 1e-6f) { return x * x < epsilon; }
#define FCOMI_ST0 _asm _emit 0xdb _asm _emit 0xf0
#define FCOMIP_ST0 _asm _emit 0xdf _asm _emit 0xf0
#define FCMOVB_ST0 _asm _emit 0xda _asm _emit 0xc0
#define FCMOVNB_ST0 _asm _emit 0xdb _asm _emit 0xc0

#define FCOMI_ST1 _asm _emit 0xdb _asm _emit 0xf1
#define FCOMIP_ST1 _asm _emit 0xdf _asm _emit 0xf1
#define FCMOVB_ST1 _asm _emit 0xda _asm _emit 0xc1
#define FCMOVNB_ST1 _asm _emit 0xdb _asm _emit 0xc1

#define FCOMI_ST2 _asm _emit 0xdb _asm _emit 0xf2
#define FCOMIP_ST2 _asm _emit 0xdf _asm _emit 0xf2
#define FCMOVB_ST2 _asm _emit 0xda _asm _emit 0xc2
#define FCMOVNB_ST2 _asm _emit 0xdb _asm _emit 0xc2

//! A global function to find MAX(a,b,c) using FCOMI/FCMOV
/*	inline_ float FCMax3(float a, float b, float c)
    {
        float Res;
        _asm	fld		[a]
        _asm	fld		[b]
        _asm	fld		[c]
        FCOMI_ST1
        FCMOVB_ST1
        FCOMI_ST2
        FCMOVB_ST2
        _asm	fstp	[Res]
        _asm	fcompp
        return Res;
    }

    //! A global function to find MIN(a,b,c) using FCOMI/FCMOV
    inline_ float FCMin3(float a, float b, float c)
    {
        float Res;
        _asm	fld		[a]
        _asm	fld		[b]
        _asm	fld		[c]
        FCOMI_ST1
        FCMOVNB_ST1
        FCOMI_ST2
        FCMOVNB_ST2
        _asm	fstp	[Res]
        _asm	fcompp
        return Res;
    }
*/
inline_ int ConvertToSortable(float f)
{
    sdword Fi = SIR_bits(f);
    sdword Fmask = (Fi >> 31);
    Fi ^= Fmask;
    Fmask &= static_cast<sdword>(~(1u << 31));
    Fi -= Fmask;
    return static_cast<int>(Fi);
}

enum FPUMode
{
    FPU_FLOOR = 0,
    FPU_CEIL = 1,
    FPU_BEST = 2,
    FPU_FORCE_DWORD = 0x7fffffff
};

FUNCTION ICECORE_API FPUMode GetFPUMode();
FUNCTION ICECORE_API void SaveFPU();
FUNCTION ICECORE_API void RestoreFPU();
FUNCTION ICECORE_API void SetFPUFloorMode();
FUNCTION ICECORE_API void SetFPUCeilMode();
FUNCTION ICECORE_API void SetFPUBestMode();

FUNCTION ICECORE_API void SetFPUPrecision24();
FUNCTION ICECORE_API void SetFPUPrecision53();
FUNCTION ICECORE_API void SetFPUPrecision64();
FUNCTION ICECORE_API void SetFPURoundingChop();
FUNCTION ICECORE_API void SetFPURoundingUp();
FUNCTION ICECORE_API void SetFPURoundingDown();
FUNCTION ICECORE_API void SetFPURoundingNear();

FUNCTION ICECORE_API int intChop(const float& f);
FUNCTION ICECORE_API int intFloor(const float& f);
FUNCTION ICECORE_API int intCeil(const float& f);

#endif // __ICEFPU_H__
