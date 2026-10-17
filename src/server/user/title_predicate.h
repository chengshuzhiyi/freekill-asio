// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "title_progress.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>

struct TitleCheck {
  std::string id, check;
  nlohmann::json params = nlohmann::json::object();
};
struct TitleCheckResult {
  std::string id;
  bool eligible = false;
  std::string reason;
  bool error = false;
};

// Immutable source snapshot; evaluations never share a Lua state across accounts.
class TitlePredicateProgram {
public:
  explicit TitlePredicateProgram(std::string source);
  explicit TitlePredicateProgram(std::map<std::string, std::shared_ptr<const TitlePredicateProgram>> programs);
  void validate(const std::vector<std::string> &checks) const;
  std::vector<TitleCheckResult> evaluate(const TitleProgress &, const std::vector<TitleCheck> &) const;
private:
  std::string source;
  std::map<std::string, std::shared_ptr<const TitlePredicateProgram>> programs;
};

// Read a declarative styles.lua with the same bounded, I/O-free Lua environment.
std::map<std::string, std::string> titleStyleCatalog(const std::string &source);

// One bounded background queue, independent of room Lua and the server event loop.
class TitlePredicateRunner {
public:
  using Completion = std::function<void(std::vector<TitleCheckResult>)>;
  TitlePredicateRunner();
  ~TitlePredicateRunner();
  TitlePredicateRunner(const TitlePredicateRunner &) = delete;
  TitlePredicateRunner &operator=(const TitlePredicateRunner &) = delete;
  bool submit(int userId, std::shared_ptr<const TitlePredicateProgram>, TitleProgress,
              std::vector<TitleCheck>, Completion, bool preview = false);
private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};
