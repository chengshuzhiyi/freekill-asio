// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_packages.h"
#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>

namespace fs = std::filesystem;
namespace {
fs::path inside(const fs::path &base, const fs::path &path) {
  const auto canonical = fs::canonical(path);
  const auto relative = canonical.lexically_relative(fs::canonical(base));
  if (relative.empty() || *relative.begin()==".." || relative.is_absolute())
    throw std::invalid_argument("称号包文件不允许链接到包目录之外。");
  return canonical;
}
std::string source(const fs::path &path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) throw std::runtime_error("无法读取样式表：" + path.string());
  const auto size = file.tellg();
  if (size<=0 || size>262144) throw std::invalid_argument("styles.lua 应为1~262144字节。");
  std::string data(size_t(size), '\0'); file.seekg(0);
  if (!file.read(data.data(),size)) throw std::runtime_error("读取样式表失败。");
  return data;
}
}

bool TitlePackages::validName(const std::string &name) {
  return !name.empty() && name.size()<=64 && name!="." && name!=".."
    && std::all_of(name.begin(),name.end(),[](unsigned char c) {
      return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9')
        || c=='_' || c=='-' || c=='.';
    });
}

TitleRewards::Snapshot TitlePackages::read(TitlePackageState &state) {
  const auto directory = state.rulesFile.empty() ? root/state.name : fs::path(state.rulesFile).parent_path();
  if (state.rulesFile.empty() && fs::exists(directory/"auto_rewards.json"))
    state.rulesFile=(directory/"auto_rewards.json").string();
  const auto relative = fs::absolute(directory).lexically_normal().lexically_relative(fs::absolute(root).lexically_normal());
  if (!relative.empty() && *relative.begin()!=".." && !relative.is_absolute()) inside(root,directory);
  const auto stylesFile = directory/"styles.lua";
  std::map<std::string,std::string> styles;
  const bool hasStyles = fs::exists(stylesFile);
  if (hasStyles) styles = titleStyleCatalog(source(inside(directory,stylesFile)));
  TitleRewards::Snapshot snapshot;
  if (!state.rulesFile.empty()) snapshot = TitleRewards::readFile(inside(directory,state.rulesFile).string());
  else if (!hasStyles) throw std::invalid_argument("称号包需要 styles.lua 或 auto_rewards.json：" + state.name);
  // Legacy rules-only packages are still supported. Rule styles also belong to this package.
  for (const auto &rule : snapshot.rules) styles.try_emplace(rule.title.style,rule.title.title);
  if (styles.size()>512) throw std::invalid_argument("每个称号包最多512个样式。");
  state.styles.clear();
  for (const auto &[code,title] : styles) {
    if (!TitleStore::validTitle({"style_check",title.empty()?"style":title,code}))
      throw std::invalid_argument("无效样式代号或显示名："+code);
    state.styles.push_back({code,title});
  }
  return snapshot;
}

void TitlePackages::apply(std::vector<TitlePackageState> states, Snapshots next) {
  if (states.size()>64) throw std::invalid_argument("最多管理64个称号包。");
  // On recovery from a failed startup, restore other selected packages before switching.
  for (auto &state : states)
    if (state.enabled && !next.contains(state.name)) next.emplace(state.name,read(state));
  std::map<std::string,std::string> owners;
  for (const auto &state : states) if (state.enabled) {
    for (const auto &style : state.styles) {
      const auto [it, inserted] = owners.emplace(style.code,state.name);
      if (!inserted) throw std::invalid_argument("样式代号冲突："+style.code+"（"+it->second+" / "+state.name+"）");
    }
  }
  auto combined = TitleRewards::combine(next);
  std::vector<AccountTitle> definitions;
  for (const auto &rule : combined.rules) definitions.push_back(rule.title);
  // Persist package state, historical style tombstones and definitions in one transaction.
  store.applyPackages(states,definitions);
  snapshots.swap(next);
  rewards.activate(std::move(combined)); // Invalidates outstanding worker results, including unload/reload.
}

void TitlePackages::initialize(const std::string &legacyRulesFile) {
  if (store.packagesInitialized()) { reload(); return; }
  std::vector<TitlePackageState> states;
  Snapshots next;
  if (!legacyRulesFile.empty() && fs::exists(legacyRulesFile)) {
    auto name = fs::path(legacyRulesFile).parent_path().filename().string();
    if (!validName(name)) name = "legacy";
    TitlePackageState state{name,legacyRulesFile,true,{}};
    next.emplace(name,read(state));
    states.push_back(std::move(state));
  }
  apply(std::move(states),std::move(next));
}

size_t TitlePackages::reload() {
  auto states = store.packages();
  Snapshots next;
  for (auto &state : states) if (state.enabled) next.emplace(state.name,read(state));
  apply(std::move(states),std::move(next));
  return rewards.rules().size();
}

void TitlePackages::load(const std::string &name) {
  if (!validName(name)) throw std::invalid_argument("扩展包名必须为1~64位字母、数字、点、下划线或连字符，不能包含路径。");
  auto states = store.packages();
  auto found = std::find_if(states.begin(),states.end(),[&](const auto &s){return s.name==name;});
  // Restore explicitly configured legacy sources from their recorded path, too.
  TitlePackageState state;
  if (found!=states.end() && !found->rulesFile.empty()) {
    state=*found; state.enabled=true;
  } else {
    const auto directory = inside(root,root/name);
    if (!fs::is_directory(directory)) throw std::invalid_argument("称号扩展包目录不存在。");
    const auto file = root/name/"auto_rewards.json";
    state={name,fs::exists(file)?file.string():"",true,{}};
  }
  auto snapshot = read(state);
  if (found==states.end()) states.push_back(state); else *found=state;
  auto next = snapshots;
  next[name] = std::move(snapshot);
  apply(std::move(states),std::move(next));
}

void TitlePackages::unload(const std::string &name) {
  if (!validName(name)) throw std::invalid_argument("无效扩展包名。");
  auto states = store.packages();
  auto found = std::find_if(states.begin(),states.end(),[&](const auto &s){return s.name==name;});
  if (found==states.end()) throw std::invalid_argument("该称号包尚未加载："+name);
  found->enabled=false;
  auto next=snapshots; next.erase(name);
  apply(std::move(states),std::move(next));
}
