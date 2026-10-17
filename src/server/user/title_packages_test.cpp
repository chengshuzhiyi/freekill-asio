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

  // Manifest definitions are authoritative and independent of all rendering Lua/files.
  const auto metaDb=folder/"metadata.db";
  auto definition=[](std::string id,std::string style) {
    return json{{"id",id},{"title",id},{"style",style}};
  };
  auto manifest=[&](std::string name) {
    return json{{"version",1},{"name",name},{"styles",{{name+".gold","gold"}}},
      {"titles",json::array({definition(name+"_private",name+".gold"),definition(name+"_earned",name+".gold")})}};
  };
  auto one=manifest("meta_one");one["rewards"]="server/rewards.json";
  auto two=manifest("meta_two");two["rewards"]="auto_rewards.json";
  auto three=manifest("meta_three");
  write(root/"meta_one/title_pack.json",one.dump());
  write(root/"meta_one/styles.lua","error('rendering Lua must not run on asio')");
  write(root/"meta_one/server/rewards.json",json{{"version",1},{"titles",json::array({
    {{"id","meta_one_earned"},{"conditions",{{"games",10}}}}
  })}}.dump());
  write(root/"meta_two/title_pack.json",two.dump());
  write(root/"meta_two/conditions.lua","return {ok=function(ctx) return ctx.games>=20 end}");
  write(root/"meta_two/auto_rewards.json",json{{"version",2},{"script","conditions.lua"},{"titles",json::array({
    {{"id","meta_two_earned"},{"check","ok"}}
  })}}.dump());
  write(root/"meta_three/title_pack.json",three.dump());
  write(root/"meta_three/auto_rewards.json","bad file deliberately not referenced by the manifest");
  {
    TitleStore store(metaDb.string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    // Existing manual definition and equipment survive metadata migration/updates.
    assert(store.upsertTitle({"meta_one_private","old name","meta_one.gold"}));
    assert(store.grant({70},"meta_one_private") && store.equip(70,"meta_one_private"));
    packs.initialize("");packs.load("meta_one");packs.load("meta_two");packs.load("meta_three");
    assert(store.catalog().size()==6 && store.profile(71).owned.empty());
    assert(store.profile(70).equipped.id=="meta_one_private");
    assert(store.profile(70).equipped.title=="meta_one_private");
    assert(fs::path(packs.packages()[0].sourceFile).filename()=="title_pack.json");
    TitleProgress progress;progress.games=9;assert(rewards.evaluate(71,progress).empty());
    progress.games=15;const auto grants=rewards.evaluate(71,progress);
    assert(grants.size()==1 && grants[0].id=="meta_one_earned");
    const auto custom=run(rewards,71,15);assert(custom.size()==1 && !custom[0].eligible);
    one["titles"][0]["title"]="new package name";write(root/"meta_one/title_pack.json",one.dump());packs.reload();
    assert(store.profile(70).equipped.title=="new package name");
    const auto generation=rewards.generation();const auto count=packs.packages().size();
    auto bad=one;
    for(int variant=0;variant<9;++variant) {
      bad=one;
      if(variant==0)bad["version"]=1.0;
      if(variant==1)bad["name"]="other_name";
      if(variant==2)bad["titles"].push_back(bad["titles"][0]);
      if(variant==3)bad["titles"][0]["style"]="undeclared.style";
      if(variant==4)bad["rewards"]="../outside.json";
      if(variant==5)bad["rewards"]="http://invalid.example/rules.json";
      if(variant==6)bad["rewards"]="server\\rules.json";
      if(variant==7)bad["grant_all"]=true;
      if(variant==8)bad["titles"][0]["users"]={"someone"};
      write(root/"meta_one/title_pack.json",bad.dump());rejects([&]{packs.reload();});
      assert(rewards.generation()==generation && packs.packages().size()==count);
      assert(store.profile(70).equipped.title=="new package name");
    }
    write(root/"meta_one/title_pack.json",one.dump());
    // Rule IDs must exist; optional legacy title/style fields must agree with the manifest.
    for(const auto &entry:json::array({
      {{"id","not_declared"},{"conditions",{{"games",1}}}},
      {{"id","meta_one_earned"},{"title","conflicting name"},{"conditions",{{"games",1}}}}
    })) {
      write(root/"meta_one/server/rewards.json",json{{"version",1},{"titles",json::array({entry})}}.dump());
      rejects([&]{packs.reload();});assert(rewards.generation()==generation);
    }
    write(root/"meta_one/server/rewards.json",json{{"version",1},{"titles",json::array({
      {{"id","meta_one_earned"},{"conditions",{{"games",10}}}}
    })}}.dump());
    auto conflict=manifest("meta_conflict");conflict["titles"][0]["id"]="meta_one_private";
    write(root/"meta_conflict/title_pack.json",conflict.dump());
    rejects([&]{packs.load("meta_conflict");});assert(rewards.generation()==generation);
    // A missing/corrupt manifest must never silently fall back to rendering Lua or old rewards.
    fs::remove(root/"meta_one/title_pack.json");rejects([&]{packs.reload();});
    write(root/"meta_one/title_pack.json","not JSON");rejects([&]{packs.reload();});
    assert(store.profile(70).equipped.title=="new package name");
    write(root/"meta_one/title_pack.json",one.dump());
    sqlite3 *db=nullptr;assert(sqlite3_open(metaDb.string().c_str(),&db)==SQLITE_OK);
    assert(sqlite3_exec(db,"CREATE TRIGGER reject_manifest BEFORE INSERT ON title_catalog WHEN NEW.id='meta_rejected_private' BEGIN SELECT RAISE(ABORT,'injected'); END;",nullptr,nullptr,nullptr)==SQLITE_OK);
    auto rejected=manifest("meta_rejected");write(root/"meta_rejected/title_pack.json",rejected.dump());
    rejects([&]{packs.load("meta_rejected");});assert(packs.packages().size()==count && rewards.generation()==generation);
    sqlite3_close(db);
    packs.unload("meta_one");assert(store.profile(70).owned.empty() && store.profile(70).equipped.id.empty());
  }
  {
    TitleStore store(metaDb.string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize(defaultFile);assert(store.profile(70).owned.empty());
    packs.load("meta_one");assert(store.profile(70).equipped.id=="meta_one_private");
    assert(store.profile(70).equipped.title=="new package name" && store.profile(71).owned.size()==1);
    assert(store.profile(72).owned.empty());
  }
  // A persisted 0.1.24 rules-file source upgrades to the adjacent manifest without touching ownership.
  package(root,"upgrade","upgrade.gold",1);
  {
    TitleStore store((folder/"upgrade.db").string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize((root/"upgrade/auto_rewards.json").string());
    assert(store.grant({80},"upgrade_award") && store.equip(80,"upgrade_award"));
  }
  auto upgrade=manifest("upgrade");upgrade["titles"]=json::array({definition("upgrade_award","upgrade.gold"),definition("upgrade_private","upgrade.gold")});
  upgrade["rewards"]="auto_rewards.json";write(root/"upgrade/title_pack.json",upgrade.dump());
  write(root/"upgrade/styles.lua","error('legacy appearance parser must be bypassed')");
  {
    TitleStore store((folder/"upgrade.db").string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize("");assert(store.profile(80).equipped.id=="upgrade_award");
    assert(fs::path(packs.packages()[0].sourceFile).filename()=="title_pack.json" && store.catalog().size()==2);
  }
  std::cout<<"PASS: metadata-only manifest registration, ID-only native/Lua rules, no private gifts, ownership-preserving migration, private ID conflicts, strict manifest references, rollback and restart\n";

  // Default-source bootstrap also recognizes a pure manifest with no legacy rule file.
  fs::remove(root/"meta_three/auto_rewards.json");
  {
    TitleStore store((folder/"manifest-only-startup.db").string().c_str());TitleRewards rewards(store);TitlePackages packs(store,rewards,root);
    packs.initialize((root/"meta_three/auto_rewards.json").string());
    assert(store.catalog().size()==2 && !rewards.enabled());
    assert(fs::path(packs.packages()[0].sourceFile).filename()=="title_pack.json");
  }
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
    for(const auto &f:{"styles.lua","title_pack.json","auto_rewards.json","server/conditions.lua"})
      if(fs::exists(fs::path(argv[2])/f)) fs::copy_file(fs::path(argv[2])/f,installed/f);
    TitleStore store((folder/"real.db").string().c_str());TitleRewards rewards(store);
    TitlePackages packs(store,rewards,folder/"real_packages");packs.initialize((installed/"auto_rewards.json").string());
    assert(rewards.rules().size()==20 && packs.packages()[0].styles.size()>20);
    if(fs::exists(installed/"title_pack.json")) assert(store.catalog().size()==36);
    assert(store.profile(1000).owned.empty());
  }
  std::cout<<"PASS: multi-package loading, independent scripts, unload/restart/restore, style tombstones, conflicts, atomic rollback, sandbox, routing, legacy migration and commands\n";
}
