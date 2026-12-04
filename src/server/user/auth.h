// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

class Server;
class Sqlite3;
class ClientSocket;

struct AuthManagerPrivate;

struct Packet;

class AuthManager {
public:
  AuthManager();
  AuthManager(AuthManager &) = delete;
  AuthManager(AuthManager &&) = delete;

  ~AuthManager() noexcept;
  std::string_view getPublicKeyCbor() const;

  void processNewConnection(std::shared_ptr<ClientSocket> conn, Packet &packet);

private:
  std::string public_key_cbor;
  std::unique_ptr<AuthManagerPrivate> p_ptr;

  bool loadSetupData(const Packet &packet);
  bool checkVersion();

  bool checkIfUuidNotBanned();
  bool checkPacks();

  std::string getBanExpire(std::map<std::string, std::string> &info);

  std::map<std::string, std::string> checkPassword();
  std::map<std::string, std::string> queryUserInfo(const std::string_view &decrypted_pw);

  void updateUserLoginData(int id);
};
