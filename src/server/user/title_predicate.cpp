// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_predicate.h"
#include <lua.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <string_view>

static_assert(LUA_VERSION_NUM == 504, "Title predicates require Lua 5.4");
static_assert(sizeof(lua_Integer) >= 8, "Title counters require 64-bit Lua integers");

namespace {
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

class VM {
public:
  lua_State *L = nullptr;
  int registry = LUA_NOREF;
  size_t used = 0;
  int ticks = 0;
  Clock::time_point deadline;
  static constexpr size_t limit = 8 * 1024 * 1024;

  static void *allocate(void *ud, void *ptr, size_t oldSize, size_t newSize) {
    auto &vm = *static_cast<VM *>(ud);
    if (!ptr) oldSize = 0;
    if (!newSize) { std::free(ptr); vm.used -= oldSize; return nullptr; }
    if (newSize > oldSize && newSize - oldSize > limit - vm.used) return nullptr;
    auto result = std::realloc(ptr, newSize);
    if (result) vm.used = vm.used - oldSize + newSize;
    return result;
  }
  static void hook(lua_State *L, lua_Debug *) {
    auto &vm = **static_cast<VM **>(lua_getextraspace(L));
    if (++vm.ticks > 200 || Clock::now() > vm.deadline)
      luaL_error(L, "称号判断超出指令或时间限制");
  }
  void budget() {
    ticks = 0; deadline = Clock::now() + std::chrono::milliseconds(20);
    lua_sethook(L, hook, LUA_MASKCOUNT, 1000);
  }
  static int noWrite(lua_State *L) { return luaL_error(L, "称号上下文和参数只读"); }
  static int readonlyNext(lua_State *L) {
    lua_settop(L, 2);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushvalue(L, 2);
    if (!lua_next(L, -2)) return 0;
    return 2;
  }
  static int readonlyPairs(lua_State *L) {
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushcclosure(L, readonlyNext, 1);
    lua_pushnil(L); lua_pushnil(L); return 3;
  }
  static int readonlyLength(lua_State *L) {
    lua_pushinteger(L, static_cast<lua_Integer>(lua_rawlen(L, lua_upvalueindex(1)))); return 1;
  }
  static void freeze(lua_State *L) {
    // Replace backing table with a proxy. No Lua API exposes the backing table.
    lua_newtable(L); lua_newtable(L);
    lua_pushvalue(L, -3); lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, noWrite); lua_setfield(L, -2, "__newindex");
    lua_pushvalue(L, -3); lua_pushcclosure(L, readonlyPairs, 1); lua_setfield(L, -2, "__pairs");
    lua_pushvalue(L, -3); lua_pushcclosure(L, readonlyLength, 1); lua_setfield(L, -2, "__len");
    lua_pushboolean(L, false); lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2); lua_remove(L, -2);
  }
  static void push(lua_State *L, const json &j, int depth = 0) {
    if (depth > 16) { luaL_error(L, "称号数据嵌套过深"); return; }
    if (j.is_object()) {
      lua_newtable(L);
      for (auto it = j.begin(); it != j.end(); ++it) {
        lua_pushlstring(L, it.key().data(), it.key().size()); push(L, it.value(), depth+1);
        lua_rawset(L, -3);
      }
      freeze(L);
    } else if (j.is_array()) {
      lua_newtable(L);
      for (size_t i = 0; i < j.size(); ++i) { push(L, j[i], depth+1); lua_rawseti(L, -2, i+1); }
      freeze(L);
    } else if (j.is_string()) {
      const auto &s = j.get_ref<const std::string &>(); lua_pushlstring(L, s.data(), s.size());
    } else if (j.is_boolean()) lua_pushboolean(L, j.get<bool>());
    else if (j.is_number_unsigned()) {
      auto n = j.get<uint64_t>();
      if (n > uint64_t(INT64_MAX)) { luaL_error(L, "称号数据整数超出范围"); return; }
      lua_pushinteger(L, static_cast<lua_Integer>(n));
    } else if (j.is_number_integer()) lua_pushinteger(L, j.get<int64_t>());
    else if (j.is_number_float()) lua_pushnumber(L, j.get<double>());
    else lua_pushnil(L);
  }
  static void library(lua_State *L, const char *name, lua_CFunction open,
                      std::initializer_list<const char *> allowed) {
    luaL_requiref(L, name, open, 0); lua_newtable(L);
    for (auto key : allowed) { lua_getfield(L, -2, key); lua_setfield(L, -2, key); }
    freeze(L);
    if (std::string_view(name)=="string") {
      // Lua string methods also use the primitive string metatable. Restrict
      // that route too, so ("..."):match/rep cannot bypass the allowlist.
      lua_pushliteral(L, ""); lua_getmetatable(L, -1);
      lua_pushvalue(L, -3); lua_setfield(L, -2, "__index"); lua_pop(L, 2);
    }
    lua_setfield(L, -3, name); lua_pop(L, 1);
  }
  struct Load { const std::string *source; VM *vm; };
  static int load(lua_State *L) {
    auto &data = *static_cast<Load *>(lua_touserdata(L, 1));
    luaL_requiref(L, "_G", luaopen_base, 0); lua_pop(L, 1);
    lua_newtable(L);
    for (auto name : {"assert", "error", "ipairs", "pairs", "select", "tonumber", "tostring", "type"}) {
      lua_getglobal(L, name); lua_setfield(L, -2, name);
    }
    library(L, "math", luaopen_math, {"abs","ceil","floor","max","min","fmod","sqrt","tointeger","type","huge","maxinteger","mininteger","pi"});
    library(L, "string", luaopen_string, {"len","sub","byte","char","lower","upper","reverse"});
    // No pattern matching, I/O, code loading, protected calls or coroutines.
    // In particular, user code cannot catch the instruction-limit hook error.
    freeze(L);
    if (luaL_loadbufferx(L, data.source->data(), data.source->size(), "@title_conditions", "t") != LUA_OK)
      return lua_error(L);
    lua_pushvalue(L, -2); lua_setupvalue(L, -2, 1);
    lua_call(L, 0, 1);
    if (!lua_istable(L, -1)) return luaL_error(L, "称号脚本必须返回判断函数表");
    data.vm->registry = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
  }
  explicit VM(const std::string &source) {
    L = lua_newstate(allocate, this);
    if (!L) throw std::runtime_error("无法初始化称号判断器");
    *static_cast<VM **>(lua_getextraspace(L)) = this;
    budget(); Load data{&source, this};
    lua_pushcfunction(L, load); lua_pushlightuserdata(L, &data);
    if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
      const auto message = error(); lua_close(L); L = nullptr;
      throw std::runtime_error(message);
    }
    lua_sethook(L, nullptr, 0, 0);
  }
  ~VM() { if (L) lua_close(L); }
  std::string error() const {
    const auto *text = lua_type(L,-1)==LUA_TSTRING ? lua_tostring(L,-1) : nullptr;
    return text ? std::string(text).substr(0,512) : "称号判断器发生错误";
  }
  struct Call { VM *vm; const TitleCheck *check; const json *context; };
  struct Validation { VM *vm; const std::vector<std::string> *checks; };
  static int validate(lua_State *L) {
    auto &data = *static_cast<Validation *>(lua_touserdata(L,1));
    for (const auto &check : *data.checks) {
      lua_rawgeti(L,LUA_REGISTRYINDEX,data.vm->registry);
      lua_pushlstring(L,check.data(),check.size()); lua_rawget(L,-2);
      if (!lua_isfunction(L,-1)) return luaL_error(L,"不存在的称号判断函数：%s",check.c_str());
      lua_pop(L,2);
    }
    return 0;
  }
  static int invoke(lua_State *L) {
    auto &data = *static_cast<Call *>(lua_touserdata(L, 1));
    lua_rawgeti(L, LUA_REGISTRYINDEX, data.vm->registry);
    lua_getfield(L, -1, data.check->check.c_str());
    if (!lua_isfunction(L, -1)) return luaL_error(L, "找不到称号判断函数");
    push(L, *data.context); push(L, data.check->params);
    lua_call(L, 2, 2);
    if (!lua_isboolean(L, -2)) return luaL_error(L, "称号判断必须返回布尔值");
    if (!lua_isnil(L, -1) && lua_type(L, -1) != LUA_TSTRING)
      return luaL_error(L, "称号判断说明必须为字符串或nil");
    return 2;
  }
};

json context(const TitleProgress &p) {
  const auto stats = [](const TitleModeProgress &s) {
    return json{{"games",s.games},{"wins",s.wins},{"losses",s.losses},{"draws",s.draws},
      {"win_rate",s.games > 0 ? double(s.wins)*100/double(s.games) : 0.0}};
  };
  json modes = json::object(), modeRoles = json::object();
  for (const auto &[mode,s] : p.modes) modes[mode] = stats(s);
  for (const auto &[mode,roles] : p.modeRoles) {
    modeRoles[mode] = json::object();
    for (const auto &[role,s] : roles) modeRoles[mode][role] = stats(s);
  }
  return {{"user_id",p.userId},{"user_name",p.userName},{"now",p.now},
          {"games",p.games},{"wins",p.wins},{"losses",p.losses},{"draws",p.draws},
          {"play_seconds",p.playSeconds},{"play_minutes",double(p.playSeconds)/60},
          {"modes",std::move(modes)},{"mode_roles",std::move(modeRoles)}};
}
}

TitlePredicateProgram::TitlePredicateProgram(std::string source) : source(std::move(source)) {}
TitlePredicateProgram::TitlePredicateProgram(std::map<std::string, std::shared_ptr<const TitlePredicateProgram>> programs)
  : programs(std::move(programs)) {}

std::map<std::string, std::string> titleStyleCatalog(const std::string &source) {
  VM vm(source);
  auto *L = vm.L;
  std::map<std::string, std::string> result;
  lua_rawgeti(L, LUA_REGISTRYINDEX, vm.registry);
  lua_pushnil(L);
  while (lua_next(L, -2)) {
    if (lua_type(L, -2) != LUA_TSTRING || !lua_istable(L, -1))
      throw std::invalid_argument("styles.lua 必须返回样式代号到样式表的映射。");
    size_t length;
    const auto *key = lua_tolstring(L, -2, &length);
    const std::string code(key, length);
    lua_pushliteral(L, "title"); lua_rawget(L, -2);
    std::string title;
    if (lua_type(L, -1) == LUA_TSTRING) {
      const auto *text = lua_tolstring(L, -1, &length); title.assign(text, length);
    } else if (!lua_isnil(L, -1)) throw std::invalid_argument("样式 title 必须为字符串。");
    lua_pop(L, 2);
    result.emplace(code, std::move(title));
    if (result.size() > 512) throw std::invalid_argument("每个称号包最多512个样式。");
  }
  return result;
}

void TitlePredicateProgram::validate(const std::vector<std::string> &checks) const {
  VM vm(source);
  VM::Validation data{&vm,&checks};
  lua_pushcfunction(vm.L,VM::validate); lua_pushlightuserdata(vm.L,&data);
  if (lua_pcall(vm.L,1,0,0)!=LUA_OK) throw std::invalid_argument(vm.error());
}
std::vector<TitleCheckResult> TitlePredicateProgram::evaluate(const TitleProgress &p, const std::vector<TitleCheck> &checks) const {
  std::vector<TitleCheckResult> results;
  const auto deadline = Clock::now()+std::chrono::milliseconds(200);
  for (const auto &check : checks) {
    if (Clock::now()>deadline) { results.push_back({check.id,false,"本次称号判断批次超时，下次检查重试",true}); continue; }
    if (!programs.empty()) {
      const auto found = programs.find(check.id);
      if (found == programs.end()) results.push_back({check.id,false,"称号脚本快照不存在",true});
      else {
        auto batch = found->second->evaluate(p, {check});
        results.insert(results.end(), batch.begin(), batch.end());
      }
      continue;
    }
    // Recreate state per predicate as well: one condition cannot poison another.
    try {
      VM vm(source); const auto data = context(p); VM::Call call{&vm,&check,&data};
      vm.budget(); lua_pushcfunction(vm.L, VM::invoke); lua_pushlightuserdata(vm.L,&call);
      if (lua_pcall(vm.L,1,2,0) != LUA_OK) results.push_back({check.id,false,vm.error(),true});
      else {
        const auto *reason = lua_tostring(vm.L,-1);
        results.push_back({check.id,bool(lua_toboolean(vm.L,-2)),reason ? std::string(reason).substr(0,512) : "",false});
      }
    } catch (const std::exception &e) { results.push_back({check.id,false,e.what(),true}); }
  }
  return results;
}

struct TitlePredicateRunner::Impl {
  struct Job { int userId; bool preview; std::shared_ptr<const TitlePredicateProgram> program; TitleProgress progress;
               std::vector<TitleCheck> checks; Completion completion; };
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Job> jobs;
  bool stopping = false;
  std::thread thread;
  Impl() : thread([this] {
    for (;;) {
      std::unique_lock lock(mutex); wake.wait(lock,[this]{return stopping || !jobs.empty();});
      if (stopping) return;
      auto job = std::move(jobs.front()); jobs.pop_front(); lock.unlock();
      try { job.completion(job.program->evaluate(job.progress,job.checks)); } catch (...) { }
    }
  }) {}
  ~Impl() {
    { std::lock_guard lock(mutex); stopping=true; jobs.clear(); }
    wake.notify_one(); thread.join();
  }
};
TitlePredicateRunner::TitlePredicateRunner() : impl(std::make_unique<Impl>()) {}
TitlePredicateRunner::~TitlePredicateRunner() = default;
bool TitlePredicateRunner::submit(int userId, std::shared_ptr<const TitlePredicateProgram> program,
                                 TitleProgress progress, std::vector<TitleCheck> checks, Completion completion, bool preview) {
  std::lock_guard lock(impl->mutex);
  if (impl->stopping || !program || userId<=0 || checks.empty()) return false;
  Impl::Job job{userId,preview,std::move(program),std::move(progress),std::move(checks),std::move(completion)};
  for (auto &queued : impl->jobs) if (queued.userId==userId && queued.preview==preview) { queued=std::move(job); return true; }
  if (impl->jobs.size()>=256) return false;
  impl->jobs.push_back(std::move(job)); impl->wake.notify_one(); return true;
}
