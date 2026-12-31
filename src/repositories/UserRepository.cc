#include "repositories/UserRepository.h"
#include "db/DbClient.h"
#include "util/Errors.h"
#include "util/Uuid.h"

#include <algorithm>
#include <cctype>
#include <drogon/orm/DbClient.h>
#include <spdlog/spdlog.h>

namespace acadia
{

static std::string normalize_username(const std::string& u)
{
    // BUG-072: usernames are case-insensitive; normalise to lowercase.
    std::string out = u;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

User UserRepository::create(const std::string& username, const std::string& password_hash, const std::string& role)
{
    auto db = db::get_db_client();
    const std::string uname = normalize_username(username);
    try {
        auto rows = db->execSqlSync("INSERT INTO users (id, username, password_hash, role)"
                                    " VALUES (gen_random_uuid(), $1, $2, $3)"
                                    " RETURNING id,  username,  password_hash,  role,  created_at,  updated_at",
                                    uname.c_str(), password_hash.c_str(), role.c_str());
        if (rows.empty())
            throw std::runtime_error("UserRepository::create: no rows returned");
        const auto& r = rows[0];
        return User{r["id"].as<std::string>(), r["username"].as<std::string>(), r["password_hash"].as<std::string>(), r["role"].as<std::string>(), r["created_at"].as<std::string>(),
                    r["updated_at"].as<std::string>()};
    }
    catch (const drogon::orm::DrogonDbException& e) {
        std::string what{e.base().what()};
        if (what.find("unique") != std::string::npos || what.find("duplicate") != std::string::npos) {
            throw ConflictError("username '" + username + "' already exists");
        }
        throw;
    }
}

std::optional<User> UserRepository::find_by_username(const std::string& username)
{
    auto db = db::get_db_client();
    // BUG-072: case-insensitive lookup.
    auto rows = db->execSqlSync("SELECT id,  username,  password_hash,  role,  created_at,  updated_at"
                                " FROM users WHERE lower(username) = lower($1)",
                                username.c_str());
    if (rows.empty())
        return std::nullopt;
    const auto& r = rows[0];
    return User{r["id"].as<std::string>(), r["username"].as<std::string>(), r["password_hash"].as<std::string>(), r["role"].as<std::string>(), r["created_at"].as<std::string>(),
                r["updated_at"].as<std::string>()};
}

std::optional<User> UserRepository::find_by_id(const std::string& id)
{
    auto db = db::get_db_client();
    auto rows = db->execSqlSync("SELECT id,  username,  password_hash,  role,  created_at,  updated_at"
                                " FROM users WHERE id = $1::UUID",
                                id.c_str());
    if (rows.empty())
        return std::nullopt;
    const auto& r = rows[0];
    return User{r["id"].as<std::string>(), r["username"].as<std::string>(), r["password_hash"].as<std::string>(), r["role"].as<std::string>(), r["created_at"].as<std::string>(),
                r["updated_at"].as<std::string>()};
}

void UserRepository::update_password(const std::string& id, const std::string& new_hash)
{
    auto db = db::get_db_client();
    db->execSqlSync("UPDATE users SET password_hash = $1,  updated_at = NOW()"
                    " WHERE id = $2::UUID",
                    new_hash.c_str(), id.c_str());
}

std::vector<User> UserRepository::list()
{
    auto db = db::get_db_client();
    auto rows = db->execSqlSync("SELECT id, username, password_hash, role, created_at, updated_at"
                                " FROM users ORDER BY created_at ASC");
    std::vector<User> out;
    for (const auto& r : rows)
        out.push_back(User{r["id"].as<std::string>(), r["username"].as<std::string>(), r["password_hash"].as<std::string>(),
                           r["role"].as<std::string>(), r["created_at"].as<std::string>(), r["updated_at"].as<std::string>()});
    return out;
}

void UserRepository::update_role(const std::string& id, const std::string& role)
{
    auto db = db::get_db_client();
    db->execSqlSync("UPDATE users SET role = $1, updated_at = NOW() WHERE id = $2::UUID", role.c_str(), id.c_str());
}

void UserRepository::remove(const std::string& id)
{
    auto db = db::get_db_client();
    db->execSqlSync("DELETE FROM users WHERE id = $1::UUID", id.c_str());
}

} // namespace acadia
