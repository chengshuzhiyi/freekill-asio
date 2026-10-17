// SPDX-License-Identifier: GPL-3.0-or-later
#include "title_packages.h"
#include "server/admin/title_command.h"
#include <sqlite3.h>
#include <cassert>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>

namespace fs = std::filesystem;
using json = nlohmann::json;
static void write(const fs::path &file, const std::string &text) {
  fs::create_directories(file.parent_path()); std::ofstream(file) << text;
}
static json rule(const std::string &id,const std::string &style) {
  return {{"id",id},{"title",id},{"style",style},{"check","check"}};
}
static void package(const fs::path &root,const std::string &name,const std::string &style,int games) {
  write(root/name/"styles.lua","return {['"+style+"']={title='private'}}");
  if (!games) return;
  write(root/name/"auto_rewards.json", json{{"version",2},{"script","check.lua"},
    {"titles",json::array({rule(name+"_award",style)})}}.dump());
  write(root/name/"check.lua","return {check=function(ctx) return ctx.games >= "+std::to_string(games)+" end}");
}
template<class F> static void rejects(F f) {
  bool failed=false;try{f();}catch(const std::exception &){failed=true;}assert(failed);
}
static std::vector<TitleCheckResult> run(TitleRewards &rewards, int user, int games) {
  TitleProgress progress;progress.games=games;
  return rewards.program()->evaluate(progress,rewards.customChecks(user,true));
}
int main(int argc,char **argv) {
  assert(argc>=2);
  const auto folder=fs::absolute(std::string(argv[1])+"-"+std::to_string(
    std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(!fs::exists(folder)); fs::create_directories(folder);
  const auto root=folder/"packages", db=folder/"titles.db";
  package(root,"alpha","alpha.gold",10); package(root,"beta","beta.gold",20);
  package(root,"static_pack","static.gold",0);
  auto defaultFile=(root/"alpha/auto_rewards.json").string();
  {
    TitleStore store(db.string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize(defaultFile);
    assert(packs.packages().size()==1 && rewards.rules().size()==1);
    packs.load("beta");packs.load("static_pack");
    assert(packs.packages().size()==3 && rewards.rules().size()==2);
    assert(store.catalog().size()==2); // Style display names never grant/register private titles.
    const auto results=run(rewards,100,15);assert(results.size()==2);
    assert(results[0].id=="alpha_award" && results[0].eligible);
    assert(results[1].id=="beta_award" && !results[1].eligible); // Same check name, different scripts.
    assert(store.upsertTitle({"private_alpha","private","alpha.gold"}));
    assert(store.upsertTitle({"unmanaged","legacy","legacy.gold"}));
    assert(store.grant({1},"private_alpha") && store.grant({1},"unmanaged"));
    assert(store.equip(1,"private_alpha"));
    const auto generation=rewards.generation();
    fs::remove(root/"alpha/styles.lua");fs::remove(root/"alpha/check.lua");
    packs.unload("alpha"); // Unload must work even when that package's files are missing/broken.
    assert(rewards.generation()>generation && rewards.rules().size()==1);
    assert(store.profile(1).owned.size()==1 && store.profile(1).equipped.id.empty());
    assert(!store.equip(1,"private_alpha") && !store.grant({2},"private_alpha"));
    assert(!store.grantAutomatic(3,"alpha_award"));
    assert(store.profile(1).owned[0].id=="unmanaged");
  }
  {
    TitleStore store(db.string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize(defaultFile); // Disabled missing alpha is not loaded on restart.
    assert(rewards.rules().size()==1 && store.profile(1).equipped.id.empty());
    package(root,"alpha","alpha.gold",10); packs.load("alpha");
    assert(store.profile(1).owned.size()==2 && store.profile(1).equipped.id=="private_alpha");
    assert(store.grantAutomatic(4,"alpha_award"));assert(store.revoke({4},"alpha_award"));
    packs.unload("alpha");packs.load("alpha");
    assert(!store.grantAutomatic(4,"alpha_award")); // Preserve admin revoke/claim protection.
    auto count=packs.packages().size();auto generation=rewards.generation();
    package(root,"collision","alpha.gold",0);
    rejects([&]{packs.load("collision");});
    assert(packs.packages().size()==count && rewards.generation()==generation);
    package(root,"duplicate","duplicate.gold",1);
    write(root/"duplicate/auto_rewards.json",json{{"version",1},{"titles",json::array({
      {{"id","alpha_award"},{"title","conflict"},{"style","duplicate.gold"},{"conditions",{{"games",1}}}}
    })}}.dump());
    rejects([&]{packs.load("duplicate");});assert(rewards.generation()==generation);
    write(root/"beta/auto_rewards.json","not JSON");
    rejects([&]{packs.reload();});assert(rewards.generation()==generation);
    assert(run(rewards,100,15).size()==2 && store.profile(1).equipped.id=="private_alpha");
    package(root,"beta","beta.gold",20);
    auto config=json::parse(std::ifstream(root/"beta/auto_rewards.json"));config["enabled"]=false;
    write(root/"beta/auto_rewards.json",config.dump());packs.reload();
    const auto checks=rewards.customChecks(100,true);assert(checks.size()==1 && checks[0].id=="alpha_award");
    // A removed style is a tombstone, not an unmanaged style that reappears accidentally.
    write(root/"alpha/styles.lua","return {['alpha.gold']={},['alpha.old']={}}");packs.load("alpha");
    assert(store.upsertTitle({"retired","retired","alpha.old"}) && store.grant({7},"retired"));
    write(root/"alpha/styles.lua","return {['alpha.gold']={}}");packs.load("alpha");
    assert(store.profile(7).owned.empty() && !store.grant({8},"retired"));
    write(root/"alpha/styles.lua","return {['alpha.gold']={},['alpha.old']={}}");packs.load("alpha");
    assert(store.profile(7).owned.size()==1);
    // Roll back package selection and definitions together if SQLite rejects a definition.
    sqlite3 *connection=nullptr;assert(sqlite3_open(db.string().c_str(),&connection)==SQLITE_OK);
    assert(sqlite3_exec(connection,"CREATE TRIGGER reject_title BEFORE INSERT ON title_catalog WHEN NEW.id='rejected_award' BEGIN SELECT RAISE(ABORT,'injected'); END;",nullptr,nullptr,nullptr)==SQLITE_OK);
    package(root,"rejected","rejected.gold",1);count=packs.packages().size();generation=rewards.generation();
    rejects([&]{packs.load("rejected");});
    assert(packs.packages().size()==count && rewards.generation()==generation);
    assert(sqlite3_exec(connection,"DROP TRIGGER reject_title",nullptr,nullptr,nullptr)==SQLITE_OK);sqlite3_close(connection);
    for(const auto &name:{"../alpha","alpha/beta",".","..","C:evil","a\\b"}) rejects([&]{packs.load(name);});
    write(root/"evil/styles.lua","while true do end");rejects([&]{packs.load("evil");});
    write(root/"evil/styles.lua","return io.open('test')");rejects([&]{packs.load("evil");});
    write(root/"evil/styles.lua","return {['bad/style']={}}");rejects([&]{packs.load("evil");});
    write(root/"evil/styles.lua","return {[1]={}}");rejects([&]{packs.load("evil");});
    std::error_code ec;fs::create_directory_symlink(root/"alpha",root/"linked_inside",ec);
    if(!ec) { // Symlink within packages is allowed; outside is rejected.
      fs::create_directory_symlink(folder,root/"linked_outside",ec);
      if(!ec) rejects([&]{packs.load("linked_outside");});
    }
    // Actual asynchronous runner routes both programs in one account job.
    package(root,"beta","beta.gold",20);packs.load("beta");
    TitlePredicateRunner runner;std::mutex mutex;std::condition_variable wake;bool done=false;
    TitleProgress progress;progress.games=15;
    const auto snapshot=rewards.program();const auto revision=rewards.generation();
    std::vector<TitleCheckResult> async;
    assert(runner.submit(100,snapshot,progress,rewards.customChecks(100,true),[&](auto result){
      std::lock_guard lock(mutex);async=std::move(result);done=true;wake.notify_one();
    }));
    {std::unique_lock lock(mutex);assert(wake.wait_for(lock,std::chrono::seconds(3),[&]{return done;}));}
    assert(async.size()==2 && async[0].eligible && !async[1].eligible);
    packs.unload("alpha");assert(revision!=rewards.generation()); // Server rejects queued old revision.
    packs.unload("beta");packs.unload("static_pack");assert(!rewards.enabled());
  }
  {
    TitleStore store(db.string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize(defaultFile);assert(!rewards.enabled() && rewards.rules().empty());
    for(const auto &state:packs.packages()) assert(!state.enabled); // No legacy auto-resurrection.
  }
  // Upgrade legacy rules-only installation, including configured paths outside packages.
  package(root,"rules_only","rules.gold",1);fs::remove(root/"rules_only/styles.lua");
  {
    TitleStore store((folder/"legacy.db").string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize((root/"rules_only/auto_rewards.json").string());
    assert(rewards.rules().size()==1 && packs.packages()[0].styles[0].code=="rules.gold");
  }
  // A damaged selected package on startup must not silently drop the other packages on recovery.
  {
    TitleStore store((folder/"recovery.db").string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize(defaultFile);packs.load("beta");
  }
  write(root/"alpha/styles.lua","error('damaged package')");
  {
    TitleStore store((folder/"recovery.db").string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    rejects([&]{packs.initialize(defaultFile);});
    packs.unload("alpha");
    assert(rewards.rules().size()==1 && rewards.rules()[0].title.id=="beta_award");
  }
  package(root,"alpha","alpha.gold",10);
  using Op=TitleAdminCommand::Operation;
  assert(parseTitleCommand({"load","other_titles"}).operation==Op::Load);
  assert(parseTitleCommand({"unload","other_titles"}).package=="other_titles");
  assert(parseTitleCommand({"packages"}).operation==Op::Packages);
  assert(parseTitleCommand({"styles"}).operation==Op::Styles);
  assert(parseTitleCommand({"styles","other_titles"}).package=="other_titles");
  for(const auto &args:std::vector<std::vector<std::string>>{{"load"},{"unload"},{"packages","x"},{"styles","x","y"}})
    rejects([&]{parseTitleCommand(args);});
  if(argc>2) {
    // Current production package, no image or QML execution required on asio.
    const auto installed=folder/"real_packages/player_titles";fs::create_directories(installed/"server");
    for(const auto &f:{"styles.lua","auto_rewards.json","server/conditions.lua"})
      fs::copy_file(fs::path(argv[2])/f,installed/f);
    TitleStore store((folder/"real.db").string().c_str());TitleRewards rewards(store);
    TitlePackages packs(store,rewards,folder/"real_packages");packs.initialize((installed/"auto_rewards.json").string());
    assert(rewards.rules().size()==20 && packs.packages()[0].styles.size()>20);
  }
  std::cout<<"PASS: multi-package loading, independent scripts, unload/restart/restore, style tombstones, conflicts, atomic rollback, sandbox, routing, legacy migration and commands\n";
}
