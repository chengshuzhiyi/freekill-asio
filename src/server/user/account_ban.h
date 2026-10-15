// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

class Sqlite3;

// expireAt == 0 represents a permanent ban. Reasons are limited to 1024 UTF-8 bytes.
void setAccountBan(Sqlite3 &db, int uid, std::string_view reason, int64_t expireAt = 0);
void clearAccountBan(Sqlite3 &db, int uid);
std::string accountBanError(Sqlite3 &db, int uid, const std::string &expiry);
int64_t accountBanDuration(std::string_view duration);
