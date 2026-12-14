/**
 * @file Tokenizer.h
 * @brief Splits a line typed by the user into command arguments.
 */
#pragma once

#include <string>
#include <vector>

namespace cli
{

/**
 * @brief Splits a command line into separate arguments.
 *
 * Rules (same as the official redis-cli):
 * - Arguments are separated by spaces or tabs.
 * - `"double quotes"` keep spaces and understand escapes:
 *   `\n`, `\t`, `\r`, `\a`, `\b`, `\xHH`, `\\` and `\"`.
 * - `'single quotes'` keep everything as typed; only `\'` is special.
 *
 * Example: `SET "my key" 'a b'` -> {"SET", "my key", "a b"}
 *
 * @param line The text the user typed.
 * @param out  Filled with the arguments (cleared first).
 * @return false if a quote was opened but never closed, true otherwise.
 */
bool Tokenize(const std::string &line, std::vector<std::string> &out);

/**
 * @brief Returns an upper-case copy of a string (ASCII only).
 * @param s Input string, e.g. "get".
 * @return Upper-case copy, e.g. "GET".
 */
std::string ToUpper(std::string s);

} // namespace cli
