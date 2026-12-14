/**
 * @file SHA.h
 * @brief A small SHA-256 implementation, used to store ACL passwords as hashes.
 */
#pragma once
#include <string>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <iomanip>

/// @name SHA-256 helper operations (from the SHA-256 standard).
/// @{
#define CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define ROTRIGHT(a, b) (((a) >> (b)) | ((a) << (32 - (b))))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define S0(x) (ROTRIGHT(x, 7) ^ ROTRIGHT(x, 18) ^ ((x) >> 3))
#define S1(x) (ROTRIGHT(x, 17) ^ ROTRIGHT(x, 19) ^ ((x) >> 10))
#define EP0(x) (ROTRIGHT(x, 2) ^ ROTRIGHT(x, 13) ^ ROTRIGHT(x, 22))
#define EP1(x) (ROTRIGHT(x, 6) ^ ROTRIGHT(x, 11) ^ ROTRIGHT(x, 25))
#define byteSwap32(x) (((x) >> 24) | (((x) & 0x00FF0000) >> 8) | (((x) & 0x0000FF00) << 8) | ((x) << 24))
#define byteSwap64(x) ((((x) >> 56) & 0x00000000000000FF) | (((x) >> 40) & 0x000000000000FF00) | (((x) >> 24) & 0x0000000000FF0000) | (((x) >> 8) & 0x00000000FF000000) | (((x) << 8) & 0x000000FF00000000) | (((x) << 24) & 0x0000FF0000000000) | (((x) << 40) & 0x00FF000000000000) | (((x) << 56) & 0xFF00000000000000))

/// @}

/// SHA-256 round constants.
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

/// One 64-byte block of input, viewed as bytes, 32-bit words or 64-bit words.
typedef union
{
    uint8_t e[64];
    uint32_t t[16];
    uint64_t s[8];
} messageBlock;

/// Where FillMessageBlock() is in the input/padding process.
typedef enum
{
    READ,  ///< Still reading input bytes.
    PAD0,  ///< Need one more block of zero padding + length.
    PAD1,  ///< Need one more block starting with 0x80, then padding + length.
    FINISH ///< All blocks produced.
} status;

/**
 * @brief Tells whether this machine stores numbers big-endian.
 * @return true on big-endian machines, false on little-endian (e.g. x86).
 */
static bool EndianCheck()
{
    int num = 1;
    if (*(char *)&num == 1)
        return false;

    return true;
}

/**
 * @brief Fills the next 64-byte block of the message, adding SHA-256 padding at the end.
 * @param data     Whole input.
 * @param dataLen  Input length in bytes.
 * @param pos      Read position in @p data (updated).
 * @param msgBlock Block to fill.
 * @param state    Padding state (updated).
 * @param numBits  Total input bits read so far (updated).
 * @return 1 if a block was produced, 0 when there are no more blocks.
 */
static int FillMessageBlock(const uint8_t *data, size_t dataLen, size_t *pos, messageBlock *msgBlock, status *state, uint64_t *numBits)
{
    if (*state == FINISH)
        return 0;

    if (*state == PAD0 || *state == PAD1)
    {
        bool needMarker = (*state == PAD1);
        for (int i = 0; i < 56; i++)
            msgBlock->e[i] = 0x00;
        if (needMarker)
            msgBlock->e[0] = 0x80;
        msgBlock->s[7] = byteSwap64(*numBits);
        *state = FINISH;
        return 1;
    }

    size_t remaining = dataLen - *pos;
    size_t numBytes = (remaining > 64) ? 64 : remaining;
    memcpy(msgBlock->e, data + *pos, numBytes);
    *pos += numBytes;
    *numBits += numBytes * 8;

    bool atEnd = (*pos >= dataLen);
    if (numBytes < 56)
    {
        msgBlock->e[numBytes] = 0x80;
        for (size_t i = numBytes + 1; i < 56; i++)
            msgBlock->e[i] = 0x00;
        msgBlock->s[7] = byteSwap64(*numBits);
        *state = FINISH;
    }
    else if (numBytes < 64)
    {
        *state = PAD0;
        msgBlock->e[numBytes] = 0x80;
        for (size_t i = numBytes + 1; i < 64; i++)
            msgBlock->e[i] = 0x00;
    }
    else if (atEnd)
        *state = PAD1;

    return 1;
}

/**
 * @brief Computes the SHA-256 hash of a string.
 * @param input Any bytes.
 * @return The hash as 64 lowercase hex characters.
 */
static std::string CalculateHash(const std::string &input)
{
    const uint8_t *data = reinterpret_cast<const uint8_t *>(input.data());
    size_t dataLen = input.size();
    size_t pos = 0;

    uint64_t numBits = 0;
    status state = READ;
    messageBlock msgBlock;

    uint32_t W[64];
    uint32_t a, b, c, d, e, f, g, h, T1, T2;

    uint32_t H[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    while (FillMessageBlock(data, dataLen, &pos, &msgBlock, &state, &numBits))
    {
        for (int j = 0; j < 16; j++)
        {
            if (EndianCheck())
                W[j] = msgBlock.t[j];
            else
                W[j] = byteSwap32(msgBlock.t[j]);
        }

        for (int j = 16; j < 64; j++)
        {
            W[j] = S1(W[j - 2]) + W[j - 7] + S0(W[j - 15]) + W[j - 16];
        }

        a = H[0];
        b = H[1];
        c = H[2];
        d = H[3];
        e = H[4];
        f = H[5];
        g = H[6];
        h = H[7];

        for (int j = 0; j < 64; j += 8)
        {
            T1 = h + EP1(e) + CH(e, f, g) + K[j] + W[j];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;

            T1 = h + EP1(e) + CH(e, f, g) + K[j + 1] + W[j + 1];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;

            T1 = h + EP1(e) + CH(e, f, g) + K[j + 2] + W[j + 2];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;

            T1 = h + EP1(e) + CH(e, f, g) + K[j + 3] + W[j + 3];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;

            T1 = h + EP1(e) + CH(e, f, g) + K[j + 4] + W[j + 4];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;

            T1 = h + EP1(e) + CH(e, f, g) + K[j + 5] + W[j + 5];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;

            T1 = h + EP1(e) + CH(e, f, g) + K[j + 6] + W[j + 6];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;

            T1 = h + EP1(e) + CH(e, f, g) + K[j + 7] + W[j + 7];
            T2 = EP0(a) + MAJ(a, b, c);
            h = g;
            g = f;
            f = e;
            e = d + T1;
            d = c;
            c = b;
            b = a;
            a = T1 + T2;
        }

        H[0] = a + H[0];
        H[1] = b + H[1];
        H[2] = c + H[2];
        H[3] = d + H[3];
        H[4] = e + H[4];
        H[5] = f + H[5];
        H[6] = g + H[6];
        H[7] = h + H[7];
    }

    std::ostringstream oss;
    for (int i = 0; i < 8; i++)
        oss << std::hex << std::setw(8) << std::setfill('0') << H[i];

    return oss.str();
}