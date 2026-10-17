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
// 仅用于读取 title_pack.json；样式外观完全由客户端负责，服务端不再解析 styles.lua。
std::string readManifestFile(const fs::path &path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) throw std::runtime_error("无法读取称号清单：" + path.string());
  const auto size = file.tellg();
  if (size<=0 || size>262144) throw std::invalid_argument("称号清单应为1~262144字节。");
  std::string data(size_t(size), '\0'); file.seekg(0);
  if (!file.read(data.data(),size)) throw std::runtime_error("读取称号清单失败。");
  return data;
}
void keys(const nlohmann::json &object, std::initializer_list<std::string_view> allowed) {
  if (!object.is_object()) throw std::invalid_argument("称号清单条目必须是对象。");
  for (auto it=object.begin();it!=object.end();++it)
    if (std::none_of(allowed.begin(),allowed.end(),[&](auto key){return key==it.key();}))
      throw std::invalid_argument("未知称号清单字段："+it.key());
}
fs::path relativeFile(const fs::path &base,const std::string &name) {
  const fs::path relative(name);
  if (name.empty() || name.find_first_of(":\\")!=name.npos || name.find('\0')!=name.npos
      || relative.is_absolute() || relative.has_root_name() || relative.extension()!=".json")
    throw std::invalid_argument("rewards必须是包内相对JSON路径。");
  for (const auto &part:relative) if (part=="..") throw std::invalid_argument("rewards不能跳出称号包。");
  return inside(base,base/relative);
}
// 把 nlohmann 的类型/越界异常统一成带字段名的中文 invalid_argument，避免向管理员抛裸 type_error。
const nlohmann::json &field(const nlohmann::json &object, const char *key, const std::string &context) {
  const auto it = object.find(key);
  if (it == object.end() || it->is_null())
    throw std::invalid_argument(context + "缺少必填字段：" + key);
  return *it;
}
std::string text(const nlohmann::json &object, const char *key, const std::string &context) {
  const auto &value = field(object, key, context);
  if (!value.is_string()) throw std::invalid_argument(context + "字段必须为字符串：" + key);
  return value.get<std::string>();
}
}

bool TitlePackages::validName(const std::string &name) {
  return !name.empty() && name.size()<=64 && name!="." && name!=".."
    && std::all_of(name.begin(),name.end(),[](unsigned char c) {
      return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9')
        || c=='_' || c=='-' || c=='.';
    });
}

TitlePackages::PackageSnapshot TitlePackages::read(TitlePackageState &state) {
  const auto directory = state.sourceFile.empty() ? root/state.name : fs::path(state.sourceFile).parent_path();
  const auto relative = fs::absolute(directory).lexically_normal().lexically_relative(fs::absolute(root).lexically_normal());
  if (!relative.empty() && *relative.begin()!=".." && !relative.is_absolute()) inside(root,directory);
  const auto manifestFile = directory/"title_pack.json";
  PackageSnapshot result;
  std::map<std::string,std::string> styles;
  if (fs::exists(manifestFile)) {
    const auto manifest = nlohmann::json::parse(readManifestFile(inside(directory,manifestFile)));
    keys(manifest,{"version","name","description","styles","titles","rewards"});
    const auto &version = field(manifest,"version","title_pack.json的");
    if (!version.is_number_integer() || version!=1)
      throw std::invalid_argument("title_pack.json的version必须为整数1。");
    if (text(manifest,"name","title_pack.json的")!=state.name)
      throw std::invalid_argument("称号清单name必须与加载的包名一致："+state.name);
    if (manifest.contains("description") && !manifest.at("description").is_string())
      throw std::invalid_argument("title_pack.json的description必须为字符串。");
    const auto &styleList=field(manifest,"styles","title_pack.json的"), &titles=field(manifest,"titles","title_pack.json的");
    if (!styleList.is_object() || styleList.size()>512 || !titles.is_array() || titles.size()>512)
      throw std::invalid_argument("styles必须为对象，titles必须为数组，每项最多512条。");
    for (auto it=styleList.begin();it!=styleList.end();++it) {
      if (!it.value().is_string())
        throw std::invalid_argument("清单样式显示名必须为字符串："+it.key());
      styles.emplace(it.key(),it.value().get<std::string>());
    }
    std::set<std::string> ids;
    for (const auto &entry:titles) {
      keys(entry,{"id","title","style"});
      AccountTitle title{text(entry,"id","清单称号"),text(entry,"title","清单称号"),text(entry,"style","清单称号")};
      if (!TitleStore::validTitle(title) || !ids.insert(title.id).second)
        throw std::invalid_argument("清单称号ID/名称/样式无效或ID重复："+title.id);
      if (!styles.contains(title.style)) throw std::invalid_argument("清单称号使用了未声明的样式："+title.style);
      result.titles.push_back(std::move(title));
    }
    if (manifest.contains("rewards")) {
      const auto path=relativeFile(directory,text(manifest,"rewards","title_pack.json的"));
      result.rewards=TitleRewards::readFile(path.string(),&result.titles);
    }
    state.sourceFile=manifestFile.string();
    // Rendering data is exclusively client-side. Never execute styles.lua for manifest packages.
  } else {
    if (fs::path(state.sourceFile).filename()=="title_pack.json")
      throw std::invalid_argument("已加载的称号清单丢失："+state.name);
    // Legacy packages keep only the explicitly recorded rule file. Nothing is
    // discovered implicitly, and styles.lua is never parsed server-side.
    if (state.sourceFile.empty())
      throw std::invalid_argument("称号包缺少title_pack.json："+state.name);
    result.rewards=TitleRewards::readFile(inside(directory,state.sourceFile).string());
    for (const auto &rule:result.rewards.rules) {
      styles.try_emplace(rule.title.style,rule.title.title);
      result.titles.push_back(rule.title);
    }
  }
  if (styles.size()>512) throw std::invalid_argument("每个称号包最多512个样式。");
  state.styles.clear();
  for (const auto &[code,title]:styles) {
    if (!TitleStore::validTitle({"style_check",title.empty()?"style":title,code}))
      throw std::invalid_argument("无效样式代号或显示名："+code);
    state.styles.push_back({code,title});
  }
  return result;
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
  std::map<std::string,TitleRewards::Snapshot> rewardSources;
  std::map<std::string,std::string> titleOwners;
  std::vector<AccountTitle> definitions;
  for (const auto &[name,snapshot]:next) {
    rewardSources.emplace(name,snapshot.rewards);
    for (const auto &title:snapshot.titles) {
      const auto [it,inserted]=titleOwners.emplace(title.id,name);
      if (!inserted) throw std::invalid_argument("称号ID冲突："+title.id+"（"+it->second+" / "+name+"）");
      definitions.push_back(title);
    }
  }
  if (definitions.size()>4096) throw std::invalid_argument("已加载称号定义总数不能超过4096。");
  auto combined = TitleRewards::combine(rewardSources);
  // Persist package state, historical style tombstones and definitions in one transaction.
  store.applyPackages(states,definitions);
  snapshots.swap(next);
  rewards.activate(std::move(combined)); // Invalidates outstanding worker results, including unload/reload.
}

void TitlePackages::initialize(const std::string &legacyRulesFile) {
  if (store.packagesInitialized()) { reload(); return; }
  std::vector<TitlePackageState> states;
  Snapshots next;
  if (!legacyRulesFile.empty() && (fs::exists(legacyRulesFile)
      || fs::exists(fs::path(legacyRulesFile).parent_path()/"title_pack.json"))) {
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
  if (found!=states.end() && !found->sourceFile.empty()) {
    state=*found; state.enabled=true;
    if (fs::path(state.sourceFile).filename()=="title_pack.json" && !fs::exists(state.sourceFile)) state.sourceFile.clear();
  } else {
    const auto directory = inside(root,root/name);
    if (!fs::is_directory(directory)) throw std::invalid_argument("称号扩展包目录不存在。");
    // Only title_pack.json is recognised for newly loaded packages.
    state={name,"",true,{}};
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
