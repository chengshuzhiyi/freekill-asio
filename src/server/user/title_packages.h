// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "title_rewards.h"
#include <filesystem>

// Package selection belongs to this server's title database, never a client request.
class TitlePackages {
public:
  TitlePackages(TitleStore &store, TitleRewards &rewards, std::filesystem::path root = "packages")
    : store(store), rewards(rewards), root(std::move(root)) {}
  void initialize(const std::string &legacyRulesFile);
  size_t reload();
  void load(const std::string &name);
  void unload(const std::string &name);
  std::vector<TitlePackageState> packages() { return store.packages(); }
  static bool validName(const std::string &name);
private:
  struct PackageSnapshot {
    TitleRewards::Snapshot rewards;
    std::vector<AccountTitle> titles;
  };
  using Snapshots = std::map<std::string, PackageSnapshot>;
  TitleStore &store;
  TitleRewards &rewards;
  std::filesystem::path root;
  Snapshots snapshots;
  PackageSnapshot read(TitlePackageState &state);
  void apply(std::vector<TitlePackageState> states, Snapshots next);
};
