// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/c-wrapper.h"
#include "core/packman.h"
#include "server/user/auth.h"
#include "server/user/account_ban.h"
#include "server/user/user_manager.h"
#include "server/user/serverplayer.h"
#include "server/server.h"
#include "network/client_socket.h"
#include "network/router.h"

#include <openssl/bn.h>
#include <openssl/rsa.h>
#include <openssl/pem.h>
#include <openssl/sha.h>
#include <openssl/md5.h>

#include <nlohmann/json.hpp>
using json = nlohmann::json;

#include "3rdparty/semver.hpp"

struct AuthManagerPrivate {
  AuthManagerPrivate();
  ~AuthManagerPrivate() {
    RSA_free(rsa);
  }

  void reset() {
    current_idx = 0;
    name = "";
    password = "";
    password_decrypted = "";
    md5 = "";
    version = "unknown";
    uuid = "";
    global_md5 = "";
    has_manifest = false;
    manifest.clear();
  }

  bool is_valid() {
    return current_idx == 5;
  }

  // 新客户端把 md5 字段编码为 "FKPKG1:<全局md5>:<json清单>"
  // 旧客户端仍是纯 md5，此时 has_manifest 保持 false
  void parseManifest() {
    static constexpr std::string_view prefix = "FKPKG1:";
    if (!md5.starts_with(prefix)) return;

    auto rest = md5.substr(prefix.size());
    auto sep = rest.find(':');
    if (sep == std::string_view::npos || sep == 0) return;

    global_md5 = std::string(rest.substr(0, sep));

    auto doc = json::parse(std::string(rest.substr(sep + 1)), nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return;

    for (auto &e : doc) {
      if (!e.is_object() || !e.contains("name") || !e.contains("hash")) continue;
      if (!e["name"].is_string() || !e["hash"].is_string()) continue;
      manifest[e["name"].get<std::string>()] = e["hash"].get<std::string>();
    }
    has_manifest = true;
  }

  void handle(cbor_data data, size_t sz) {
    auto sv = std::string_view { (char *)data, sz };
    switch (current_idx) {
      case 0:
        name = sv;
        break;
      case 1:
        password = sv;
        break;
      case 2:
        md5 = sv;
        break;
      case 3:
        version = sv;
        break;
      case 4:
        uuid = sv;
        break;
    }
    current_idx++;
  }

  RSA *rsa;

  // setup message
  std::weak_ptr<ClientSocket> client;
  std::string_view name;
  std::string_view password;
  std::string_view password_decrypted;
  std::string_view md5;
  std::string_view version;
  std::string_view uuid;

  // 包同步
  std::string global_md5;
  bool has_manifest = false;
  std::map<std::string, std::string> manifest;

  // parsing
  int current_idx;
};

AuthManagerPrivate::AuthManagerPrivate() {
  rsa = RSA_new();
  if (!std::filesystem::is_directory("server")) {
    throw std::runtime_error("server/ is not a directory so I can't generate key pairs. Quitting!");
  }
  if (!std::filesystem::exists("server/rsa_pub")) {
    BIGNUM *bne = BN_new();
    BN_set_word(bne, RSA_F4);
    RSA_generate_key_ex(rsa, 2048, bne, NULL);

    BIO *bp_pub = BIO_new_file("server/rsa_pub", "w+");
    PEM_write_bio_RSAPublicKey(bp_pub, rsa);
    BIO *bp_pri = BIO_new_file("server/rsa", "w+");
    PEM_write_bio_RSAPrivateKey(bp_pri, rsa, NULL, NULL, 0, NULL, NULL);

    BIO_free_all(bp_pub);
    BIO_free_all(bp_pri);
    chmod("server/rsa", 0600);
    BN_free(bne);
  }

  FILE *keyFile = fopen("server/rsa_pub", "r");
  PEM_read_RSAPublicKey(keyFile, &rsa, NULL, NULL);
  fclose(keyFile);
  keyFile = fopen("server/rsa", "r");
  PEM_read_RSAPrivateKey(keyFile, &rsa, NULL, NULL);
  fclose(keyFile);
}

AuthManager::AuthManager() {
  p_ptr = std::make_unique<AuthManagerPrivate>();

  std::string public_key;
  std::ifstream file("server/rsa_pub");
  if (file) {
    std::ostringstream ss;
    ss << file.rdbuf();
    public_key = ss.str();
  }

  auto bin = json::to_cbor(
    json::binary(
      std::vector<std::uint8_t>(public_key.begin(), public_key.end()))
  );
  public_key_cbor = std::string(bin.begin(), bin.end());
}

AuthManager::~AuthManager() noexcept {
}

std::string_view AuthManager::getPublicKeyCbor() const {
  return public_key_cbor;
}

void AuthManager::processNewConnection(std::shared_ptr<ClientSocket> conn, Packet &packet) {
  conn->timerSignup->cancel();
  auto &server = Server::instance();
  auto &user_manager = server.user_manager();

  p_ptr->client = conn;

  if (!loadSetupData(packet)) { return; }
  if (!checkVersion()) { return; }
  if (!checkIfUuidNotBanned()) { return; }
  if (!checkPacks()) { return; }

  auto obj = checkPassword();
  if (obj.empty()) return;

  int id = atoi(obj["id"].c_str());
  updateUserLoginData(id);
  user_manager.createNewPlayer(conn, p_ptr->name, obj["avatar"], id, p_ptr->uuid,
                               p_ptr->manifest, p_ptr->has_manifest);
}

static struct cbor_callbacks callbacks = cbor_empty_callbacks;
static std::once_flag callbacks_flag;
static void init_callbacks() {
  callbacks.string = [](void *u, cbor_data data, uint64_t sz) {
    static_cast<AuthManagerPrivate *>(u)->handle(data, sz);
  };
  callbacks.byte_string = [](void *u, cbor_data data, uint64_t sz) {
    static_cast<AuthManagerPrivate *>(u)->handle(data, sz);
  };
}

bool AuthManager::loadSetupData(const Packet &packet) {
  std::call_once(callbacks_flag, init_callbacks);
  auto data = packet.cborData;
  cbor_decoder_result res;
  int consumed = 0;

  if (packet._len != 4 || packet.requestId != -2 ||
    packet.type != (Router::TYPE_NOTIFICATION | Router::SRC_CLIENT | Router::DEST_SERVER) ||
    packet.command != "Setup")
  {
    goto FAIL;
  }

  p_ptr->reset();
  // 一个array带5个bytes 懒得判那么细了解析出5个就行
  for (int i = 0; i < 6; i++) {
    res = cbor_stream_decode(
      (cbor_data)data.data() + consumed,
      data.size() - consumed,
      &callbacks,
      p_ptr.get()
    );
    if (res.status != CBOR_DECODER_FINISHED) {
      break;
    }
    consumed += res.read;
  }

  if (!p_ptr->is_valid()) {
    goto FAIL;
  }

  p_ptr->parseManifest();

  return true;

FAIL:
  spdlog::warn("Invalid setup string: {}", p_ptr->version);
  if (auto client = p_ptr->client.lock()) {
    Server::instance().sendEarlyPacket(*client, "ErrorDlg", "INVALID SETUP STRING");
    client->disconnectFromHost("invalid setup string");
  }

  return false;
}

bool AuthManager::checkVersion() {
  semver::range_set range;
  semver::parse(">=0.5.27 <0.6.0", range);

  auto client = p_ptr->client.lock();
  if (!client) return false;

  const char *errmsg;

  auto &ver = p_ptr->version;
  semver::version version;
  if (semver::parse(ver, version) && range.contains(version)) {
    return true;
  } else {
    errmsg = R"(["server supports version %1, please update","0.5.27+"])";
  }

  Server::instance().sendEarlyPacket(*client, "ErrorDlg", errmsg);
  client->disconnectFromHost("version mismatch");
  return false;
}


bool AuthManager::checkIfUuidNotBanned() {
  auto &server = Server::instance();
  auto &db = server.database();
  auto uuid_str = p_ptr->uuid;
  if (!Sqlite3::checkString(uuid_str)) return false;

  auto result2 = db.select(
    fmt::format("SELECT * FROM banuuid WHERE uuid='{}';", uuid_str));

  if (result2.empty()) return true;

  if (auto client = p_ptr->client.lock(); client) {
    Server::instance().sendEarlyPacket(*client, "ErrorDlg", "you have been banned!");
    spdlog::info("Refused banned UUID: {}", uuid_str);
    client->disconnectFromHost("banned");
  }
  return false;
}

bool AuthManager::checkPacks() {
  auto &server = Server::instance();
  auto client = p_ptr->client.lock();
  if (!client) return false;

  auto &conf = server.config();
  auto &packman = PackMan::instance();

  // 新客户端 + required 模式：只校验配置中列出的必需包
  if (p_ptr->has_manifest && conf.packSyncMode == "required") {
    std::vector<std::string> missing;
    for (const auto &name : conf.requiredPacks) {
      auto info = packman.findPack(name);
      if (!info) {
        spdlog::warn("required pack '{}' is not installed on this server", name);
        continue;
      }
      auto it = p_ptr->manifest.find(name);
      if (it == p_ptr->manifest.end() || it->second != info->hash) {
        missing.push_back(name);
      }
    }

    if (missing.empty()) return true;

    json packs = json::array();
    for (const auto &p : packman.packsFor(missing)) {
      packs.push_back({
        { "name", p.name },
        { "url", p.url },
        { "hash", p.hash },
      });
    }
    auto bin = json::to_cbor(json {
      { "mode", "required" },
      { "packs", packs },
    });

    server.sendEarlyPacket(*client, "ErrorMsg",
      "Missing required expansion packs. Please download them and reconnect.");
    server.sendEarlyPacket(*client, "UpdatePackage", std::string(bin.begin(), bin.end()));
    client->disconnectFromHost("missing required packs");
    return false;
  }

  // 旧客户端，或 all 模式：保持原有的全局 MD5 校验
  std::string client_md5 = p_ptr->has_manifest
    ? p_ptr->global_md5
    : std::string(p_ptr->md5);

  if (server.getMd5() != client_md5) {
    server.sendEarlyPacket(*client, "ErrorMsg", "MD5 check failed!");
    server.sendEarlyPacket(*client, "UpdatePackage", packman.summary());
    client->disconnectFromHost("md5 mismatch");
    return false;
  }

  return true;
}

std::map<std::string, std::string> AuthManager::queryUserInfo(const std::string_view &password) {
  auto &server = Server::instance();
  auto &db = server.database();

  auto sql_find = fmt::format("SELECT * FROM userinfo WHERE name='{}';", p_ptr->name);
  // 只统计最近30天内活跃过的账号，避免历史死号占满设备名额
  auto sql_count_uuid = fmt::format(
    "SELECT COUNT(DISTINCT u.id) AS cnt FROM uuidinfo u "
    "INNER JOIN userinfo a ON u.id = a.id "
    "INNER JOIN usergameinfo g ON u.id = g.id "
    "WHERE u.uuid='{}' AND a.id > 0 AND g.lastLoginTime > {} - 30 * 86400;",
    p_ptr->uuid, std::chrono::duration_cast<std::chrono::seconds>(
      std::chrono::system_clock::now().time_since_epoch()).count());

  auto result = db.select(sql_find);
  if (!result.empty()) return result[0];

  // 以下为注册流程

  auto result2 = db.select(sql_count_uuid);
  auto num = atoi(result2[0]["cnt"].c_str());
  if (num >= server.config().maxPlayersPerDevice) {
    spdlog::warn("Device registration limit hit: uuid={} active_accounts={}",
                 p_ptr->uuid, num);
    return {};
  }

  char saltbuf[9];
  {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint32_t> dis;
    snprintf(saltbuf, 9, "%08x", dis(gen));
  }

  auto pw = std::string(password) + saltbuf;
  unsigned char hash[SHA256_DIGEST_LENGTH];
  SHA256((const u_char *)pw.data(), pw.size(), hash);

  std::string passwordHash;
  passwordHash.reserve(64);
  for (int i = 0; i < SHA256_DIGEST_LENGTH; ++i) {
    char buf[3];
    snprintf(buf, sizeof(buf), "%02x", hash[i]);
    passwordHash += buf;
  }

  auto sql_reg = fmt::format(
    "INSERT INTO userinfo "
    "(name, password, salt, avatar, lastLoginIp, banned) "
    "VALUES ('{}','{}','{}','{}','{}',{});",

    p_ptr->name,
    passwordHash,
    saltbuf,
    "liubei",
    p_ptr->client.lock()->peerAddress(),
    "FALSE"
  );

  db.exec(sql_reg);

  result = db.select(sql_find);
  auto obj = result[0];

  using namespace std::chrono;
  auto now = system_clock::now();
  auto timestamp = duration_cast<seconds>(now.time_since_epoch()).count();
  auto info_update = fmt::format(
    "INSERT INTO usergameinfo (id, registerTime) VALUES ({}, {});",
    obj["id"], timestamp
  );
  db.exec(info_update);

  return result[0];
}

std::string AuthManager::getBanExpire(std::map<std::string, std::string> &info) {
  auto &server = Server::instance();
  auto &db = server.database();

  auto result = db.select(fmt::format(
    "SELECT uid, expireAt FROM tempban WHERE uid={};",
    info["id"]
  ));
  if (result.empty()) return "forever";

  using namespace std::chrono;
  int64_t expire = atoll(result[0]["expireAt"].c_str());
  auto tp = system_clock::time_point(seconds(expire));

  if (tp <= system_clock::now()) {
    clearAccountBan(db, std::stoi(info["id"]));
    return "expired";
  }

  std::time_t now_time_t = system_clock::to_time_t(tp);
  std::tm local_tm = *std::localtime(&now_time_t);

  return fmt::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.",
               local_tm.tm_year + 1900, local_tm.tm_mon + 1, local_tm.tm_mday,
               local_tm.tm_hour, local_tm.tm_min, local_tm.tm_sec);

}

std::map<std::string, std::string> AuthManager::checkPassword() {
  auto &server = Server::instance();
  auto &um = server.user_manager();
  bool passed = false;
  std::string error_msg = "";

  // p_ptr的数据
  auto client = p_ptr->client.lock();
  auto name = p_ptr->name;

  // 密码相关数据
  std::string decrypted_pw;
  std::string passwordHash;

  // 数据库查询结果
  std::map<std::string, std::string> obj;

  if (!client) {
    goto FAIL;
  }

  if (name.empty() || !Sqlite3::checkString(name)
    || !server.checkBanWord(name)) {

    error_msg = "invalid user name";
    goto FAIL;
  }

  if (!server.nameIsInWhiteList(name)) {
    error_msg = "user name not in whitelist";
    goto FAIL;
  }

  {
    char buf[4096] = {0};
    RSA_private_decrypt(
      RSA_size(p_ptr->rsa), (const u_char *)p_ptr->password.data(),
      (u_char *)buf, p_ptr->rsa, RSA_PKCS1_PADDING
    );
    decrypted_pw = std::string { buf };
  }

  if (decrypted_pw.size() > 32) {
    // TODO: 先不加密吧，把CBOR搭起来先
    // auto aes_bytes = decrypted_pw.first(32);

    // tell client to install aes key
    // server->sendEarlyPacket(client, "InstallKey", "");
    // client->installAESKey(aes_bytes);
    decrypted_pw = decrypted_pw.substr(32);
  } else {
    error_msg = "unknown password error";
    goto FAIL;
  }

  obj = queryUserInfo(decrypted_pw);
  if (obj.empty()) {
    error_msg = "cannot register more new users on this device";
    goto FAIL;
  }

  // check ban account
  if (obj["banned"] != "0") {
    try {
      auto expiry = getBanExpire(obj);
      if (expiry != "expired") {
        passed = false;
        error_msg = accountBanError(server.database(), std::stoi(obj["id"]), expiry);
        goto FAIL;
      }
    } catch (const std::exception &e) {
      spdlog::error("Cannot check ban for uid {}: {}", obj["id"], e.what());
      passed = false;
      error_msg = nlohmann::json::array({"%1", "暂时无法校验账号封禁状态，请稍后重试。"}).dump();
      goto FAIL;
    }
  }

  // check if password is the same
  decrypted_pw += obj["salt"];
  unsigned char hash[SHA256_DIGEST_LENGTH];
  SHA256((const u_char *)decrypted_pw.data(), decrypted_pw.size(), hash);

  passwordHash.reserve(64);
  for (int i = 0; i < SHA256_DIGEST_LENGTH; ++i) {
    char buf[3];
    snprintf(buf, sizeof(buf), "%02x", hash[i]);
    passwordHash += buf;
  }
  passed = (passwordHash == obj["password"]);
  if (!passed) {
    error_msg = "username or password error";
    goto FAIL;
  }

  if (auto player = um.findPlayer(atoi(obj["id"].c_str())).lock(); player) {
    // 只要在线就踢 无脑顶号
    if (player->isOnline()) {
      player->doNotify("ErrorDlg", "others logged in again with this name");
      player->emitKicked();
    }

    if (player->insideGame()) {
      updateUserLoginData(player->getId());
      player->setPackManifest(p_ptr->manifest, p_ptr->has_manifest);
      spdlog::info("{}[/{}] reconnected (uid={},connid={})",
                   player->getScreenName(), client->peerAddress(), player->getId(), player->getConnId());
      player->reconnect(client);
      passed = true;
      return {};
    }
  }

FAIL:
  if (!passed) {
    if (auto c = p_ptr->client.lock(); c) {
      server.sendEarlyPacket(*c, "ErrorDlg", error_msg);
      c->disconnectFromHost(error_msg);
    }
    return {};
  }

  return obj;
}

void AuthManager::updateUserLoginData(int id) {
  auto &server = Server::instance();
  auto &db = server.database();
  auto client = p_ptr->client.lock();
  if (!client) return;

  server.beginTransaction();

  auto sql_update = fmt::format(
    "UPDATE userinfo SET lastLoginIp='{}' WHERE id={};", client->peerAddress(), id);
  db.exec(sql_update);

  auto uuid_update = fmt::format(
    "REPLACE INTO uuidinfo (id, uuid) VALUES ({}, '{}');", id, p_ptr->uuid);
  db.exec(uuid_update);

  // 来晚了，有很大可能存在已经注册但是表里面没数据的人
  db.exec(fmt::format("INSERT OR IGNORE INTO usergameinfo (id) VALUES ({});", id));

  using namespace std::chrono;
  auto now = system_clock::now();
  auto timestamp = duration_cast<seconds>(now.time_since_epoch()).count();
  auto info_update = fmt::format(
    "UPDATE usergameinfo SET lastLoginTime={} where id={};", timestamp, id);
  db.exec(info_update);

  server.endTransaction();
}
