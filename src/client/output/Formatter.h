/**
 * @file Formatter.h
 * @brief Turns a Reply into the text that is printed for the user.
 */
#pragma once

#include <string>

#include "client/protocol/Reply.h"

namespace cli
{

/**
 * @brief Wraps a string in double quotes and escapes special characters.
 *
 * Newlines become `\n`, tabs become `\t`, and other unprintable bytes
 * become `\xHH`, so the output always fits on one line.
 *
 * @param s The raw string.
 * @return The quoted string, e.g. `hi\nthere` -> `"hi\\nthere"`.
 */
std::string Quote(const std::string &s);

/**
 * @brief Formats a reply the way the official redis-cli does.
 *
 * Examples:
 * - Status `OK`        -> `OK`
 * - Integer `3`        -> `(integer) 3`
 * - Bulk `hello`       -> `"hello"`
 * - Nil                -> `(nil)`
 * - Array ["a", ["b"]] -> `1) "a"` / `2) 1) "b"`
 *
 * @param reply  The reply to format.
 * @param indent Number of spaces to put before every line after the first.
 *               Used for nested arrays; callers normally leave it at 0.
 * @return The formatted text (no trailing newline).
 */
std::string FormatPretty(const Reply &reply, size_t indent = 0);

/**
 * @brief Formats a reply as plain values with no quotes or type labels.
 *
 * Useful in shell scripts: `GET key` prints just the value.
 * Array elements are printed one per line; nil prints an empty string.
 *
 * @param reply The reply to format.
 * @return The formatted text (no trailing newline).
 */
std::string FormatRaw(const Reply &reply);

/**
 * @brief Picks FormatRaw() or FormatPretty().
 * @param reply The reply to format.
 * @param raw   true for raw output, false for pretty output.
 * @return The formatted text (no trailing newline).
 */
std::string Format(const Reply &reply, bool raw);

} // namespace cli
