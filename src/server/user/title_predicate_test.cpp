// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_rewards.h"
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>

#ifdef NDEBUG
#error Title predicate tests require assertions
#endif

using json = nlohmann::json;
namespace fs = std::filesystem;
static void save(const fs::path &p,const std::string &s) { std::ofstream f(p,std::ios::binary); f<<s; assert(f.good()); }
static std::string read(const fs::path &p) { std::ifstream f(p,std::ios::binary); return {std::istreambuf_iterator<char>(f),{}}; }
template<class F> static void throws(F f) { bool failed=false; try { f(); } catch(const std::exception &) {failed=true;} assert(failed); }
static json title(std::string id,std::string check,json params) {
  return {{"id",id},{"title","custom title"},{"style","player_titles.gold"},{"check",check},{"params",params}};
}
static bool owns(TitleStore &s,int uid,std::string id) {
  for(const auto &t:s.profile(uid).owned) if(t.id==id)return true;
  return false;
}
int main(int argc,char **argv) {
  assert(argc==3);
  const fs::path dir=fs::path(argv[1])/("run-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  const fs::path config=dir/"rules.json",script=dir/"conditions.lua";
  const auto realScript=read(argv[2]);save(script,realScript);
  TitleProgress p; p.userId=7;p.userName="player";p.games=200;p.playSeconds=36000;p.now=1800000000;
  p.wins=120;p.losses=70;p.draws=10;p.modes["mode_a"]={100,60,35,5};p.modes["mode_b"]={100,60,35,5};
  TitlePredicateProgram shipped(realScript);
  shipped.validate({"mode_games","mode_win_rate","mode_wins","all","any","after"});
  auto result=shipped.evaluate(p,{
    {"a","mode_games",{{"mode","mode_a"},{"min_games",100}}},
    {"b","mode_win_rate",{{"mode","mode_a"},{"min_games",100},{"min_win_rate",60}}},
    {"c","mode_win_rate",{{"mode","mode_a"},{"min_games",101},{"min_win_rate",60}}},
    {"d","mode_games",{{"mode","missing"},{"min_games",1}}},
    {"e","mode_wins",{{"mode","mode_a"},{"min_wins",61}}},
    {"f","mode_games",{{"mode","mode_a"},{"min_games",-1}}}
  });
  assert(result[0].eligible && result[1].eligible && !result[2].eligible && !result[3].eligible && !result[4].eligible);
  assert(result[5].error && !result[5].eligible);
  auto rounded=p;rounded.modes["mode_a"]={100000,59999,40001,0};
  assert(!shipped.evaluate(rounded,{{"r","mode_win_rate",{{"mode","mode_a"},{"min_games",100},{"min_win_rate",60}}}})[0].eligible);
  json children=json::array({{{"check","mode_games"},{"params",{{"mode","mode_a"},{"min_games",100}}}},
                            {{"check","play_minutes"},{"params",{{"min_minutes",600}}}}});
  assert(shipped.evaluate(p,{{"combo","all",{{"checks",children}}}})[0].eligible);
  children[1]["params"]["min_minutes"]=601;
  assert(!shipped.evaluate(p,{{"combo","all",{{"checks",children}}}})[0].eligible);
  assert(shipped.evaluate(p,{{"combo","any",{{"checks",children}}}})[0].eligible);
  std::cout<<"PASS: real package predicates, per-mode boundaries, raw win rate, missing modes, all/any\n";

  auto identities=p;
  identities.modeRoles["identity"]["lord"]={20,10,8,2};
  identities.modeRoles["loyal_brave"]["lord"]={30,15,15,0};
  identities.modeRoles["landlord"]["lord"]={1000,1000,0,0};
  identities.modeRoles["duo"]["loyalist"]={1000,1000,0,0};
  const auto lordParams=json{{"modes",json::array({"identity","loyal_brave"})},{"role","lord"},{"min_games",50},{"min_win_rate",50}};
  auto roles=shipped.evaluate(identities,{
    {"lord","role_win_rate",lordParams},
    {"one_mode","role_win_rate",{{"mode","identity"},{"role","lord"},{"min_games",50},{"min_win_rate",50}}},
    {"missing","role_win_rate",{{"mode","missing"},{"role","lord"},{"min_games",50},{"min_win_rate",50}}},
    {"wrong_role","role_games",{{"modes",json::array({"identity","loyal_brave"})},{"role","loyalist"},{"min_games",50}}},
    {"games","role_games",{{"modes",json::array({"identity","loyal_brave"})},{"role","lord"},{"min_games",50}}},
    {"wins","role_wins",{{"modes",json::array({"identity","loyal_brave"})},{"role","lord"},{"min_wins",25}}},
    {"duplicates","role_win_rate",{{"modes",json::array({"identity","identity"})},{"role","lord"},{"min_games",40},{"min_win_rate",50}}}
  });
  assert(roles[0].eligible && !roles[0].error && !roles[1].eligible && !roles[2].eligible && !roles[3].eligible);
  assert(roles[4].eligible && roles[5].eligible && roles[6].error && !roles[6].eligible);
  auto near=identities;near.modeRoles["identity"]["lord"]={10000,4999,5001,0};
  assert(!shipped.evaluate(near,{{"rounded_role","role_win_rate",{{"mode","identity"},{"role","lord"},{"min_games",50},{"min_win_rate",50}}}})[0].eligible);
  TitlePredicateProgram immutableRole("return {edit=function(c,p) c.mode_roles.identity.lord.wins=999;return true end}");
  assert(immutableRole.evaluate(identities,{{"readonly","edit",json::object()}})[0].error);
  std::cout<<"PASS: selected-mode role sums, raw role win rate, missing roles, duplicate modes and read-only role snapshots\n";

  const std::string sandbox=R"(local n=0;return {
    safe=function(c,p) return os==nil and io==nil and require==nil and load==nil and debug==nil and pcall==nil and ("x").rep==nil and ("x").match==nil end,
    ctx=function(c,p) c.modes.mode_a.wins=999;return true end,
    params=function(c,p) p.x=4;return true end,
    spin=function() while true do end end,
    memory=function() local t={} for i=1,1000000 do t[i]={i,i,i} end return true end,
    exhaust=function() local s="x" for i=1,30 do s=s..s end return true end,
    bad=function() return 1 end,
    reason=function() return true,42 end,
    state=function() n=n+1;return n==1 end,
    healthy=function() return true,"ok" end
  })";
  TitlePredicateProgram restricted(sandbox);restricted.validate({"safe","ctx","params","spin","memory","bad","reason","state"});
  const auto start=std::chrono::steady_clock::now();
  auto limits=restricted.evaluate(p,{{"safe","safe",{}},{"ctx","ctx",{}},{"params","params",{}},
    {"spin","spin",{}},{"memory","memory",{}},{"bad","bad",{}},{"reason","reason",{}},{"state1","state",{}},{"state2","state",{}},{"ok","healthy",{}}});
  assert(limits[0].eligible);
  for(int i=1;i<=6;i++) assert(limits[i].error && !limits[i].eligible);
  assert(limits[7].eligible && limits[8].eligible && limits[9].eligible);
  const auto memory=restricted.evaluate(p,{{"exhaust","exhaust",json::object()}});
  assert(memory[0].error && memory[0].reason.find("memory")!=std::string::npos);
  assert(std::chrono::steady_clock::now()-start<std::chrono::seconds(2));
  throws([]{TitlePredicateProgram("while true do end").validate({});});
  throws([]{TitlePredicateProgram("return {broken =").validate({});});
  throws([&]{shipped.validate({"missing"});});
  std::cout<<"PASS: read-only data, hidden string methods, strict booleans, limits and isolated states\n";

  TitleStore store((dir/"titles.db").string().c_str());TitleRewards rewards(store);
  const auto legacy=dir/"legacy.json";
  save(legacy,json({{"version",1},{"titles",json::array({
    {{"id","native_games"},{"title","games"},{"style","player_titles.gold"},{"conditions",{{"games",100}}}},
    {{"id","native_time"},{"title","time"},{"style","player_titles.gold"},{"conditions",{{"play_minutes",60}}}},
    {{"id","native_any"},{"title","any"},{"style","player_titles.gold"},{"conditions",{{"games",1000},{"play_minutes",120}}},{"match","any"}},
    {{"id","native_all"},{"title","all"},{"style","player_titles.gold"},{"conditions",{{"games",200},{"play_minutes",600}}},{"match","all"}}
  })}}).dump());
  assert(rewards.loadFile(legacy.string())==4);assert(rewards.evaluate(99,{}).empty());
  auto realAwards=rewards.evaluate(99,{100,0});assert(realAwards.size()==1);
  assert(rewards.evaluate(98,{0,7200}).size()==2);
  assert(rewards.evaluate(97,{1000,0}).size()==2);
  assert(rewards.evaluate(96,{200,36000}).size()==4);
  json rules={{"version",2},{"script","conditions.lua"},{"enabled",true},{"titles",json::array({
    title("mode_master","mode_win_rate",{{"mode","mode_a"},{"min_games",100},{"min_win_rate",60}}),
    {{"id","legacy"},{"title","legacy"},{"style","player_titles.frost"},{"conditions",{{"games",200}}}}
  })}};
  save(config,rules.dump());assert(rewards.loadFile(config.string())==2);
  assert(rewards.evaluate(7,p).size()==1 && owns(store,7,"legacy") && !owns(store,7,"mode_master"));
  auto candidates=rewards.customChecks(7);assert(candidates.size()==1);
  auto decisions=rewards.program()->evaluate(p,candidates);assert(decisions[0].eligible);
  assert(store.grantAutomatic(7,decisions[0].id));assert(rewards.customChecks(7).empty());
  assert(rewards.customChecks(7,true).size()==1); // Inspection includes already-owned rules.
  assert(store.revoke({7},"mode_master"));assert(!store.grantAutomatic(7,"mode_master"));
  const auto revision=rewards.generation();const auto oldProgram=rewards.program();
  save(script,"return {oops = ");throws([&]{rewards.loadFile(config.string());});
  assert(rewards.generation()==revision && rewards.program()==oldProgram && oldProgram->evaluate(p,candidates)[0].eligible);
  save(script,realScript);auto invalid=rules;invalid["titles"][0]["id"]="must_not_register";
  invalid["titles"][0]["check"]="missing";save(config,invalid.dump());throws([&]{rewards.loadFile(config.string());});
  for(const auto &t:store.catalog())assert(t.id!="must_not_register");
  invalid=rules;invalid["script"]="../outside.lua";save(config,invalid.dump());throws([&]{rewards.loadFile(config.string());});
  invalid=rules;invalid["titles"][0]["conditions"]={{"games",1}};save(config,invalid.dump());throws([&]{rewards.loadFile(config.string());});
  invalid=rules;invalid["version"]=1;save(config,invalid.dump());throws([&]{rewards.loadFile(config.string());});
  rules["enabled"]=false;save(config,rules.dump());rewards.loadFile(config.string());
  assert(rewards.evaluate(8,p).empty() && rewards.customChecks(8).empty());
  std::cout<<"PASS: legacy rewards, custom grants, admin revoke, preview, atomic reload and traversal rejection\n";

  std::mutex mutex;std::condition_variable done;bool completed=false;
  {
    TitlePredicateRunner runner;
    assert(runner.submit(7,std::make_shared<TitlePredicateProgram>(realScript),p,candidates,[&](auto output){
      std::lock_guard lock(mutex);assert(output.size()==1 && output[0].eligible);completed=true;done.notify_one();
    }));
    std::unique_lock lock(mutex);assert(done.wait_for(lock,std::chrono::seconds(2),[&]{return completed;}));
    assert(!runner.submit(0,oldProgram,p,candidates,[](auto){}));
  }
  std::cout<<"PASS: independent background runner and graceful shutdown\n";
  {
    TitlePredicateRunner runner;std::mutex gateMutex;std::condition_variable gateWake;
    bool started=false,released=false;int callbacks=0;
    auto program=std::make_shared<TitlePredicateProgram>("return {yes=function()return true end}");
    const std::vector<TitleCheck> yes={{"yes","yes",json::object()}};
    runner.submit(90,program,p,yes,[&](auto){
      std::unique_lock lock(gateMutex);started=true;gateWake.notify_all();
      gateWake.wait(lock,[&]{return released;});
    });
    {std::unique_lock lock(gateMutex);assert(gateWake.wait_for(lock,std::chrono::seconds(2),[&]{return started;}));}
    auto callback=[&](auto){std::lock_guard lock(gateMutex);++callbacks;gateWake.notify_all();};
    assert(runner.submit(7,program,p,yes,callback,false));
    assert(runner.submit(7,program,p,yes,callback,true));
    {std::lock_guard lock(gateMutex);released=true;}gateWake.notify_all();
    {std::unique_lock lock(gateMutex);assert(gateWake.wait_for(lock,std::chrono::seconds(2),[&]{return callbacks==2;}));}
  }
  std::cout<<"PASS: inspection jobs never replace pending automatic grants\n";
}
