// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// A finite binary32 number is an integer times a power of two. Summing the
// integer products exactly preserves small determinants through cancellation.
#if defined(ANGLE_HOST_SOFTWARE_BVH)
#define BVH_LOCAL
#define BVH_REF(Type) Type &
#define BVH_BITS(value) gl::bitCast<uint32_t>(value)
#elif defined(ANGLE_METAL_SOFTWARE_BVH)
#define BVH_LOCAL static
#define BVH_REF(Type) thread Type &
#define BVH_FLOAT3 float3
#define BVH_FLOAT4 float4
#define BVH_INT3 int3
#define BVH_BITS(value) as_type<uint>(value)
#define BVH_FLOAT(bits) as_type<float>(bits)
#else
#define BVH_LOCAL
#define BVH_REF(Type) inout Type
#define BVH_FLOAT3 vec3
#define BVH_FLOAT4 vec4
#define BVH_INT3 ivec3
#define BVH_BITS(value) floatBitsToUint(value)
#define BVH_FLOAT(bits) uintBitsToFloat(bits)
#endif

// Three binary32 factors have a minimum product exponent of -447.
// Twenty-seven words cover all six signed products up to that exponent
// plus 864 bits, including the sign and any carries.
#define BVH_FIRST_BIT_EXPONENT (-447)
#define BVH_WORD_COUNT 27

struct BvhFactor
{
    uint significand;
    int exponent;
    bool negative;
};

struct BvhInteger
{
    uint words[BVH_WORD_COUNT];
};

BVH_LOCAL BvhFactor bvhDecodeFloat(float value)
{
    uint bits = BVH_BITS(value);
    uint exponent = (bits >> 23u) & 255u;
    BvhFactor result;
    result.significand = (bits & 0x7fffffu) | (exponent == 0u ? 0u : 0x800000u);
    result.exponent = exponent == 0u ? -149 : int(exponent) - 150;
    result.negative = (bits & 0x80000000u) != 0u;
    return result;
}

BVH_LOCAL uint bvhMultiplyHigh(uint a, uint b)
{
#if defined(ANGLE_HOST_SOFTWARE_BVH)
    return uint((uint64_t(a) * b) >> 32u);
#elif defined(ANGLE_METAL_SOFTWARE_BVH)
    return mulhi(a, b);
#else
    uint high, low;
    umulExtended(a, b, high, low);
    return high;
#endif
}

BVH_LOCAL BvhInteger bvhZeroInteger()
{
    BvhInteger result;
    for (int i = 0; i < BVH_WORD_COUNT; ++i)
        result.words[i] = 0u;
    return result;
}

BVH_LOCAL void bvhAddProduct(BVH_REF(BvhInteger) sum, BvhFactor a, BvhFactor b,
                            BvhFactor c, bool subtract)
{
    if (a.significand == 0u || b.significand == 0u || c.significand == 0u)
        return;

    uint low = a.significand * b.significand;
    uint high = bvhMultiplyHigh(a.significand, b.significand);
    uint middleCarry = bvhMultiplyHigh(low, c.significand);
    uint product0 = low * c.significand;
    uint product1 = high * c.significand + middleCarry;
    uint product2 = bvhMultiplyHigh(high, c.significand) + uint(product1 < middleCarry);

    int bitOffset = a.exponent + b.exponent + c.exponent - BVH_FIRST_BIT_EXPONENT;
    int baseWord = bitOffset / 32;
    uint shift = uint(bitOffset % 32);
    uint words[4];
    words[0] = product0 << shift;
    words[1] = product1 << shift;
    words[2] = product2 << shift;
    words[3] = 0u;
    if (shift != 0u)
    {
        words[1] |= product0 >> (32u - shift);
        words[2] |= product1 >> (32u - shift);
        words[3] = product2 >> (32u - shift);
    }

    bool negative = ((a.negative != b.negative) != c.negative) != subtract;
    uint carry = uint(negative);
    for (int i = baseWord; i < BVH_WORD_COUNT; ++i)
    {
        int relativeWord = i - baseWord;
        if (relativeWord >= 4 && carry == uint(negative))
            break;
        uint word = relativeWord < 4 ? words[relativeWord] : 0u;
        uint addend = negative ? ~word : word;
        uint next = sum.words[i] + addend;
        uint result = next + carry;
        carry = uint(next < sum.words[i] || result < next);
        sum.words[i] = result;
    }
}

#if defined(ANGLE_HOST_SOFTWARE_BVH)
bool bvhInvertibleTransform(const float *transform)
{
    // Products of two binary32 coefficients are exact in binary64. Use
    // binary64 when its determinant is larger than a conservative error
    // bound. Otherwise use the same integer sum as the GPU builder.
    const double a = transform[0], b = transform[1], c = transform[2];
    const double d = transform[4], e = transform[5], f = transform[6];
    const double g = transform[8], h = transform[9], i = transform[10];
    const double positive0 = e * i, positive1 = f * g, positive2 = d * h;
    const double negative0 = f * h, negative1 = d * i, negative2 = e * g;
    const double determinant = a * (positive0 - negative0) + b * (positive1 - negative1) +
                               c * (positive2 - negative2);
    const double magnitude = std::abs(a) * (std::abs(positive0) + std::abs(negative0)) +
                             std::abs(b) * (std::abs(positive1) + std::abs(negative1)) +
                             std::abs(c) * (std::abs(positive2) + std::abs(negative2));
    if (std::abs(determinant) > magnitude * (8.0 * std::numeric_limits<double>::epsilon()))
        return true;

    BvhFactor coefficients[9];
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            coefficients[row * 3 + col] = bvhDecodeFloat(transform[row * 4 + col]);

    BvhInteger exact = bvhZeroInteger();
    for (int col = 0; col < 3; ++col)
    {
        int next = (col + 1) % 3;
        int last = (col + 2) % 3;
        bvhAddProduct(exact, coefficients[col], coefficients[3 + next], coefficients[6 + last],
                      false);
        bvhAddProduct(exact, coefficients[col], coefficients[3 + last], coefficients[6 + next],
                      true);
    }
    for (uint word : exact.words)
    {
        if (word != 0u)
            return true;
    }
    return false;
}
#else
struct BvhScaled
{
    float significand;
    int exponent;
};

struct BvhInverse
{
    BVH_FLOAT4 rows[3];
    BVH_INT3 exponents[3];
};

BVH_LOCAL BvhScaled bvhLeadingBits(BVH_REF(BvhInteger) value)
{
    bool negative = (value.words[BVH_WORD_COUNT - 1] & 0x80000000u) != 0u;
    if (negative)
    {
        uint carry = 1u;
        for (int i = 0; i < BVH_WORD_COUNT; ++i)
        {
            value.words[i] = ~value.words[i] + carry;
            carry = uint(carry != 0u && value.words[i] == 0u);
        }
    }

    BvhScaled result;
    result.significand = 0.0f;
    result.exponent = 0;
    for (int i = BVH_WORD_COUNT - 1; i >= 0; --i)
    {
        uint word = value.words[i];
        if (word == 0u)
            continue;
#ifdef ANGLE_METAL_SOFTWARE_BVH
        uint shift = clz(word);
#else
        uint shift = uint(31 - findMSB(word));
#endif
        uint leading = word << shift;
        if (shift != 0u && i > 0)
            leading |= value.words[i - 1] >> (32u - shift);
        result.significand = float(leading) * (1.0f / 4294967296.0f);
        if (negative)
            result.significand = -result.significand;
        result.exponent = BVH_FIRST_BIT_EXPONENT + i * 32 + 32 - int(shift);
        break;
    }
    return result;
}

// Apply the power of two after division. This preserves representable
// subnormals even on a GPU that flushes float arithmetic results to zero.
BVH_LOCAL float bvhPackScaledFloat(float significand, int exponent)
{
    uint bits = BVH_BITS(significand);
    uint sign = bits & 0x80000000u;
    if ((bits & 0x7fffffffu) == 0u)
        return significand;
    int biasedExponent = int((bits >> 23u) & 255u) + exponent;
    if (biasedExponent >= 255)
        return BVH_FLOAT(sign | 0x7f800000u);
    if (biasedExponent > 0)
        return BVH_FLOAT(sign | (uint(biasedExponent) << 23u) | (bits & 0x7fffffu));
    if (biasedExponent < -23)
        return BVH_FLOAT(sign);

    uint shift = uint(1 - biasedExponent);
    uint mantissa = (bits & 0x7fffffu) | 0x800000u;
    uint truncated = mantissa >> shift;
    uint halfway = 1u << (shift - 1u);
    uint remainder = mantissa & ((1u << shift) - 1u);
    if (remainder > halfway || (remainder == halfway && (truncated & 1u) != 0u))
        ++truncated;
    return BVH_FLOAT(sign | truncated);
}

BVH_LOCAL bool bvhFiniteRow(BVH_FLOAT4 row)
{
    for (int i = 0; i < 4; ++i)
    {
        if ((BVH_BITS(row[i]) & 0x7f800000u) == 0x7f800000u)
            return false;
    }
    return true;
}

BVH_LOCAL bool bvhLostNormalizedElement(BVH_FLOAT3 original, BVH_FLOAT3 normalized)
{
    for (int i = 0; i < 3; ++i)
    {
        if ((BVH_BITS(original[i]) & 0x7fffffffu) != 0u &&
            (BVH_BITS(normalized[i]) & 0x7f800000u) == 0u)
            return true;
    }
    return false;
}

BVH_LOCAL bool bvhReliableDeterminant(BVH_FLOAT3 row0, BVH_FLOAT3 row1,
                                     BVH_FLOAT3 row2, float determinant)
{
    BVH_FLOAT3 a = abs(row0);
    BVH_FLOAT3 b = abs(row1);
    BVH_FLOAT3 c = abs(row2);
    float magnitude = dot(a, b.yzx * c.zxy + b.zxy * c.yzx);
    // Allow headroom above the rounding error of the six normalized products.
    return abs(determinant) > magnitude * (1.0f / 65536.0f);
}

BVH_LOCAL bool bvhReliableTranslation(BVH_FLOAT3 row, BVH_FLOAT3 translation, float result)
{
    float magnitude = dot(abs(row), abs(translation));
    return magnitude == 0.0f || abs(result) > magnitude * (1.0f / 65536.0f);
}

BVH_LOCAL bool bvhExactInverse(BVH_FLOAT4 row0, BVH_FLOAT4 row1, BVH_FLOAT4 row2,
                               BVH_REF(BvhInverse) inverse)
{
    if (!bvhFiniteRow(row0) || !bvhFiniteRow(row1) || !bvhFiniteRow(row2))
        return false;

    BVH_FLOAT4 inputRows[3];
    inputRows[0] = row0;
    inputRows[1] = row1;
    inputRows[2] = row2;
    BvhFactor coefficients[9];
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            coefficients[row * 3 + col] = bvhDecodeFloat(inputRows[row][col]);

    BvhInteger denominator = bvhZeroInteger();
    for (int col = 0; col < 3; ++col)
    {
        int next = (col + 1) % 3;
        int last = (col + 2) % 3;
        bvhAddProduct(denominator, coefficients[col], coefficients[3 + next],
                      coefficients[6 + last], false);
        bvhAddProduct(denominator, coefficients[col], coefficients[3 + last],
                      coefficients[6 + next], true);
    }
    BvhScaled determinant = bvhLeadingBits(denominator);
    if (determinant.significand == 0.0f)
        return false;

    BvhFactor one;
    one.significand = 1u;
    one.exponent = 0;
    one.negative = false;
    for (int row = 0; row < 3; ++row)
    {
        BvhInteger translation = bvhZeroInteger();
        for (int col = 0; col < 3; ++col)
        {
            // The adjugate transposes cofactors. Cyclic row and column
            // order includes the cofactor sign without a parity test.
            int r0 = ((col + 1) % 3) * 3;
            int r1 = ((col + 2) % 3) * 3;
            int c0 = (row + 1) % 3;
            int c1 = (row + 2) % 3;
            BvhInteger cofactor = bvhZeroInteger();
            bvhAddProduct(cofactor, coefficients[r0 + c0], coefficients[r1 + c1], one, false);
            bvhAddProduct(cofactor, coefficients[r0 + c1], coefficients[r1 + c0], one, true);
            BvhScaled numerator = bvhLeadingBits(cofactor);
            float ratio = numerator.significand / determinant.significand;
            int exponent = numerator.exponent - determinant.exponent;
            float entry = bvhPackScaledFloat(ratio, exponent);
            uint magnitude = BVH_BITS(entry) & 0x7fffffffu;
            // Store subnormals separately as well. A shader may flush an
            // input that would become normal after multiplying a coordinate.
            bool needsExponent = magnitude == 0x7f800000u ||
                                 (magnitude < 0x00800000u &&
                                  (BVH_BITS(ratio) & 0x7fffffffu) != 0u);
            inverse.rows[row][col] = needsExponent ? ratio : entry;
            inverse.exponents[row][col] = needsExponent ? exponent : 0;
            // Accumulate the translated cofactor before dividing. The inverse
            // coefficient may not be representable as a standalone float.
            BvhFactor position = bvhDecodeFloat(inputRows[col].w);
            bvhAddProduct(translation, coefficients[r0 + c0], coefficients[r1 + c1],
                          position, true);
            bvhAddProduct(translation, coefficients[r0 + c1], coefficients[r1 + c0],
                          position, false);
        }
        BvhScaled offset = bvhLeadingBits(translation);
        // The matrix accessor narrows its translation to binary32. A value
        // outside that range does not invalidate the linear inverse or the ray.
        inverse.rows[row].w = bvhPackScaledFloat(offset.significand / determinant.significand,
                                                offset.exponent - determinant.exponent);
    }
    return true;
}

#endif  // ANGLE_HOST_SOFTWARE_BVH

#undef BVH_FIRST_BIT_EXPONENT
#undef BVH_WORD_COUNT
#undef BVH_LOCAL
#undef BVH_REF
#undef BVH_FLOAT3
#undef BVH_FLOAT4
#undef BVH_INT3
#undef BVH_BITS
#undef BVH_FLOAT
