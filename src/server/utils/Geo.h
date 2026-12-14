/**
 * @file Geo.h
 * @brief Math for geo commands: geohash encoding/decoding and distance on Earth.
 *
 * Locations are stored in sorted sets. The score is a 52-bit geohash made by
 * interleaving 26 bits of latitude with 26 bits of longitude.
 */
#pragma once
#define _USE_MATH_DEFINES

#include <cmath>
#include <vector>
#include <string>
#include <cstdint>
#include <iostream>
#include "server/types.h"

using namespace std;

/// @name Limits of the geohash grid (same as Redis).
/// @{
constexpr double MAX_LONGITUDE = 180.0;
constexpr double MIN_LONGITUDE = -180.0;
constexpr double MAX_LATITUDE = 85.05112878;
constexpr double MIN_LATITUDE = -85.05112878;
constexpr double EARTH_RADIUS_METER = 6372797.560856; ///< Earth radius used by Redis, in meters.
/// @}

/// Size of the latitude range in degrees.
constexpr double LATITUDE_RANGE = MAX_LATITUDE - MIN_LATITUDE;
/// Size of the longitude range in degrees.
constexpr double LONGITUDE_RANGE = MAX_LONGITUDE - MIN_LONGITUDE;

/**
 * @brief Converts degrees to radians.
 * @param angle Angle in degrees.
 * @return Angle in radians.
 */
inline double DegreeToRadian(double angle)
{
    return M_PI * angle / 180.0;
}

/**
 * @brief Spreads 32 bits out so there is a 0 bit between each of them.
 *
 * Bit i of the input moves to bit 2*i of the output. Used to interleave
 * latitude and longitude bits.
 *
 * @param v Input bits.
 * @return The spread-out bits.
 */
inline uint64_t Spread_Int32_To_Int64(uint32_t v)
{
    uint64_t result = v;
    result = (result | (result << 16)) & 0x0000FFFF0000FFFFULL;
    result = (result | (result << 8)) & 0x00FF00FF00FF00FFULL;
    result = (result | (result << 4)) & 0x0F0F0F0F0F0F0F0FULL;
    result = (result | (result << 2)) & 0x3333333333333333ULL;
    result = (result | (result << 1)) & 0x5555555555555555ULL;
    return result;
}

/**
 * @brief Reverse of Spread_Int32_To_Int64(): keeps the even bits and packs them together.
 * @param v Interleaved bits.
 * @return The 32 packed bits.
 */
inline uint32_t Compact_Int64_To_Int32(uint64_t v)
{
    v = v & 0x5555555555555555ULL;
    v = (v | (v >> 1)) & 0x3333333333333333ULL;
    v = (v | (v >> 2)) & 0x0F0F0F0F0F0F0F0FULL;
    v = (v | (v >> 4)) & 0x00FF00FF00FF00FFULL;
    v = (v | (v >> 8)) & 0x0000FFFF0000FFFFULL;
    v = (v | (v >> 16)) & 0x00000000FFFFFFFFULL;
    return static_cast<uint32_t>(v);
}

/**
 * @brief Combines two 32-bit numbers into one geohash by alternating their bits.
 * @param x Grid latitude number (goes into the even bits).
 * @param y Grid longitude number (goes into the odd bits).
 * @return The interleaved 64-bit value.
 */
inline uint64_t Interleave(uint32_t x, uint32_t y)
{
    uint64_t x_spread = Spread_Int32_To_Int64(x);
    uint64_t y_spread = Spread_Int32_To_Int64(y);
    uint64_t y_shifted = y_spread << 1;
    return x_spread | y_shifted;
}

/**
 * @brief Turns grid cell numbers back into a latitude/longitude.
 * @param grid_latitude_number  Latitude cell (0 .. 2^26-1).
 * @param grid_longitude_number Longitude cell (0 .. 2^26-1).
 * @return The center point of that cell.
 */
inline Location Convert_Grid_Numbers_To_Coordinates(uint32_t grid_latitude_number, uint32_t grid_longitude_number)
{
    double grid_latitude_min = MIN_LATITUDE + LATITUDE_RANGE * (grid_latitude_number / pow(2, 26));
    double grid_latitude_max = MIN_LATITUDE + LATITUDE_RANGE * ((grid_latitude_number + 1) / pow(2, 26));
    double grid_longitude_min = MIN_LONGITUDE + LONGITUDE_RANGE * (grid_longitude_number / pow(2, 26));
    double grid_longitude_max = MIN_LONGITUDE + LONGITUDE_RANGE * ((grid_longitude_number + 1) / pow(2, 26));

    Location result;
    result.latitude = (grid_latitude_min + grid_latitude_max) / 2;
    result.longitude = (grid_longitude_min + grid_longitude_max) / 2;

    return result;
}

/**
 * @brief Distance between two points on Earth (Haversine formula).
 * @param loc1 First point.
 * @param loc2 Second point.
 * @return Distance in meters.
 */
inline double HaversineDistance(const Location &loc1, const Location &loc2)
{
    double latRad1 = DegreeToRadian(loc1.latitude);
    double latRad2 = DegreeToRadian(loc2.latitude);
    double lonRad1 = DegreeToRadian(loc1.longitude);
    double lonRad2 = DegreeToRadian(loc2.longitude);

    double v = sin((lonRad2 - lonRad1) / 2);
    if (v == 0.0) return EARTH_RADIUS_METER * fabs(latRad2 - latRad1);

    double u = sin((latRad2 - latRad1) / 2);
    double a = u * u + cos(latRad1) * cos(latRad2) * v * v;

    return 2.0 * EARTH_RADIUS_METER * asin(sqrt(a));
}