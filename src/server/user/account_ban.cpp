// SPDX-License-Identifier: GPL-3.0-or-later
#include "account_ban.h"
#include <charconv>
#include <chrono>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>
#include <nlohmann/json.hpp>
#include "core/c-wrapper.h"

namespace {
// 100 年上限
constexpr int64_t kMaxBanSpan = 3153600000LL;

int64_t maxBanExpireAt() {
  const auto now = std::chrono::duration_cast<std::chrono::seconds>(
    std::chrono::system_clock::now().time_since_epoch()).count();
  return now + kMaxBanSpan;
}

std::string sqlText(std::string_view text) {
  // Encode data as an SQLite TEXT literal without interpreting SQL punctuation.
  static constexpr char hex[] = "0123456789abcdef";
  std::string result = "CAST(X'";
  for (unsigned char c : text) {
    result += hex[c >> 4];
    result += hex[c & 15];
  }
  return result + "' AS TEXT)";
}

std::string htmlText(std::string_view text) {
  std::string result;
  for (char c : text) {
    switch (c) {
    case '&': result += "&amp;"; break;
    case '<': result += "&lt;"; break;
    case '>': result += "&gt;"; break;
    case '"': result += "&quot;"; break;
    default: result += c;
    }
  }
  return result;
}
}

void setAccountBan(Sqlite3 &db, int uid, std::string_view reason, int64_t expireAt) {
  // expireAt 为 0 表示永久封禁；正数须落在合理时间窗口内，避免绕过 duration 上限。
  if (uid <= 0 || expireAt < 0 || expireAt > maxBanExpireAt() || reason.size() > 1024)
    throw std::invalid_argument("Invalid account ban or reason exceeds 1024 bytes.");
  for (unsigned char c : reason) {
    if (c < 32 || c == 127)
      throw std::invalid_argument("Ban reason cannot contain control characters.");
  }
  const auto id = std::to_string(uid);
  std::vector<std::string> sql{
    "UPDATE userinfo SET banned=1 WHERE id=" + id + ";",
    "DELETE FROM tempban WHERE uid=" + id + ";",
    "DELETE FROM account_ban_reason WHERE uid=" + id + ";"
  };
  if (expireAt != 0)
    sql.push_back("INSERT INTO tempban(uid,expireAt) VALUES(" + id + ","
      + std::to_string(expireAt) + ");");
  if (!reason.empty())
    sql.push_back("INSERT INTO account_ban_reason(uid,reason) VALUES(" + id + ","
      + sqlText(reason) + ");");
  db.execTransaction(sql);
}

void clearAccountBan(Sqlite3 &db, int uid) {
  if (uid <= 0) throw std::invalid_argument("Invalid account ID.");
  const auto id = std::to_string(uid);
  db.execTransaction({
    "UPDATE userinfo SET banned=0 WHERE id=" + id + ";",
    "DELETE FROM tempban WHERE uid=" + id + ";",
    "DELETE FROM account_ban_reason WHERE uid=" + id + ";"
  });
}

std::string accountBanError(Sqlite3 &db, int uid, const std::string &expiry) {
  const auto result = db.select("SELECT reason FROM account_ban_reason WHERE uid="
    + std::to_string(uid) + ";");
  const auto reason = result.empty() ? std::string{} : result[0].at("reason");
  // Preserve existing translated messages for historical bans with no reason.
  if (reason.empty()) {
    if (expiry == "forever") return "you have been banned!";
    return nlohmann::json::array({"you have been banned! expire at %1", expiry}).dump();
  }
  std::string message = "<p>您的账号已被封禁。</p><p>解封时间：";
  message += expiry == "forever" ? "永久封禁" : htmlText(expiry);
  message += "</p><p>封禁理由：" + htmlText(reason) + "</p>";
  // Existing ErrorDlg accepts [translation template, argument].
  return nlohmann::json::array({"%1", message}).dump();
}

int64_t accountBanDuration(std::string_view duration) {
  if (duration.empty()) throw std::invalid_argument("Missing ban duration.");
  int64_t value = 0;
  const auto [end, error] = std::from_chars(duration.data(), duration.data() + duration.size(), value);
  if (error != std::errc{} || value <= 0)
    throw std::invalid_argument("Duration must be a positive integer with m/h/d/mo suffix.");
  const auto unit = duration.substr(static_cast<size_t>(end - duration.data()));
  const int64_t multiplier = unit == "m" ? 60 : unit == "h" ? 3600
    : unit == "d" ? 86400 : unit == "mo" ? 2592000 : 0;
  // Cap at 100 years to avoid both arithmetic and platform calendar overflow.
  if (multiplier == 0 || value > kMaxBanSpan / multiplier)
    throw std::invalid_argument("Invalid ban duration (maximum 100 years; m/h/d/mo).");
  return value * multiplier;
}
