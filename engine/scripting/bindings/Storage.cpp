// storage.*: save files for games (engine/scripting/README.md "Storage"). Plain Lua tables are
// written as JSON to <game folder>/saves/<name>.json and read back as tables.
//   storage.save(name, table) -> true | nil, message
//   storage.load(name) -> table | nil [, message]   nil and no message: there is no such save
//   storage.exists(name) -> boolean
//   storage.delete(name) -> boolean                 true if a file was removed
//   storage.list() -> { { name = "...", modified = unix seconds }, ... }  sorted by name
// name: 1 to 64 characters of a-z, 0-9, "_" and "-" (it cannot leave the saves folder).
// Values: nil, booleans, numbers (integers stay integers), strings, and tables that are either
// lists (keys 1..n) or have only string keys; at most 64 levels deep and 16 MiB once written.
// Anything else (functions, entities, vec3, mixed or sparse tables, cycles) is an error that
// names the key path, for example "entities[3].turn". A file is written to a temporary name
// and then renamed, so an interrupted save never leaves a broken file.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <unordered_set>
#include <vector>

#include "core/JsonUtil.h"
#include "scripting/bindings/Bindings.h"

namespace engine::bindings {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

constexpr std::size_t kMaxName = 64;
constexpr int kMaxDepth = 64;
constexpr std::size_t kMaxBytes = 16u * 1024u * 1024u;

bool valid_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxName) return false;
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

std::string check_name(const sol::object& name, const char* function) {
    if (name.get_type() != sol::type::string) {
        throw sol::error(std::format("{}: the name must be a string such as \"slot1\"", function));
    }
    std::string n = name.as<std::string>();
    if (!valid_name(n)) {
        throw sol::error(std::format("{}: name \"{}\": expected 1 to {} characters of a-z, 0-9, _ and -", function,
                                     n, kMaxName));
    }
    return n;
}

fs::path saves_folder(const ScriptHost::Impl& host) {
    return host.context.saves_folder.empty() ? host.context.game_folder / "saves" : host.context.saves_folder;
}

std::string key_path(const std::string& parent, const std::string& key) {
    return parent.empty() ? key : parent + "." + key;
}

struct Writer {
    lua_State* L;
    std::unordered_set<const void*> open;  // tables on the current path (cycles)

    Json value(const sol::object& v, const std::string& path, int depth) {
        switch (v.get_type()) {
            case sol::type::lua_nil: return nullptr;
            case sol::type::boolean: return v.as<bool>();
            case sol::type::string: return v.as<std::string>();
            case sol::type::number: {
                v.push(L);
                const bool integer = lua_isinteger(L, -1) != 0;
                const lua_Integer i = integer ? lua_tointeger(L, -1) : 0;
                const lua_Number n = lua_tonumber(L, -1);
                lua_pop(L, 1);
                if (integer) return static_cast<std::int64_t>(i);
                if (!std::isfinite(n)) throw where(path, "numbers must be finite (not inf or nan)");
                return static_cast<double>(n);
            }
            case sol::type::table: return table(v.as<sol::table>(), path, depth);
            default:
                throw where(path, std::format("a {} cannot be saved; save plain values and tables",
                                              sol::type_name(L, v.get_type())));
        }
    }

    Json table(const sol::table& t, const std::string& path, int depth) {
        if (depth >= kMaxDepth) throw where(path, std::format("tables are nested more than {} levels deep", kMaxDepth));
        t.push(L);
        const void* id = lua_topointer(L, -1);
        lua_pop(L, 1);
        if (!open.insert(id).second) throw where(path, "the table contains itself (a cycle)");
        if (t[sol::metatable_key].get_type() == sol::type::table) {
            throw where(path, "a table with a metatable (an object) cannot be saved; copy its fields to a plain table");
        }
        std::vector<std::pair<std::string, sol::object>> named;
        std::vector<std::pair<lua_Integer, sol::object>> numbered;
        for (const auto& [k, val] : t) {
            if (k.get_type() == sol::type::string) {
                named.emplace_back(k.as<std::string>(), val);
                continue;
            }
            bool integer = false;
            lua_Integer i = 0;
            if (k.get_type() == sol::type::number) {
                k.push(L);
                integer = lua_isinteger(L, -1) != 0;
                if (integer) i = lua_tointeger(L, -1);
                lua_pop(L, 1);
            }
            if (!integer) {
                throw where(path, std::format("a {} key cannot be saved; use string keys or a list",
                                              sol::type_name(L, k.get_type())));
            }
            numbered.emplace_back(i, val);
        }
        Json out;
        if (!named.empty() && !numbered.empty()) {
            throw where(path, "the table mixes a list part and string keys; use one or the other");
        }
        if (!named.empty()) {
            std::sort(named.begin(), named.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            out = Json::object();
            for (const auto& [k, val] : named) out[k] = value(val, key_path(path, k), depth + 1);
        } else {
            std::sort(numbered.begin(), numbered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            out = Json::array();
            for (std::size_t n = 0; n < numbered.size(); ++n) {
                if (numbered[n].first != static_cast<lua_Integer>(n + 1)) {
                    throw where(path, std::format("the list has a gap or a key out of 1..n (key {}); use a list "
                                                  "without holes or string keys",
                                                  numbered[n].first));
                }
                out.push_back(value(numbered[n].second, std::format("{}[{}]", path, n + 1), depth + 1));
            }
        }
        open.erase(id);
        return out;
    }

    static sol::error where(const std::string& path, const std::string& what) {
        return sol::error(std::format("storage.save: {}: {}", path.empty() ? "the table" : path, what));
    }
};

sol::object to_lua(sol::state_view lua, const Json& j) {
    switch (j.type()) {
        case Json::value_t::null: return sol::lua_nil;
        case Json::value_t::boolean: return sol::make_object(lua, j.get<bool>());
        case Json::value_t::string: return sol::make_object(lua, j.get<std::string>());
        case Json::value_t::number_integer: return sol::make_object(lua, static_cast<lua_Integer>(j.get<std::int64_t>()));
        case Json::value_t::number_unsigned:
            return sol::make_object(lua, static_cast<lua_Integer>(j.get<std::uint64_t>()));
        case Json::value_t::number_float: return sol::make_object(lua, j.get<double>());
        case Json::value_t::array: {
            sol::table t = lua.create_table(static_cast<int>(j.size()), 0);
            int i = 1;
            for (const auto& v : j) t[i++] = to_lua(lua, v);
            return t;
        }
        case Json::value_t::object: {
            sol::table t = lua.create_table(0, static_cast<int>(j.size()));
            for (const auto& [k, v] : j.items()) t[k] = to_lua(lua, v);
            return t;
        }
        default: return sol::lua_nil;
    }
}

std::int64_t unix_seconds(fs::file_time_type t) {
    using namespace std::chrono;
    const auto sys = time_point_cast<system_clock::duration>(t - fs::file_time_type::clock::now() + system_clock::now());
    return duration_cast<seconds>(sys.time_since_epoch()).count();
}

}  // namespace

void bind_storage(ScriptHost::Impl& host) {
    sol::table storage = host.lua.create_named_table("storage");

    storage["save"] = [&host](sol::object name_obj, sol::object data, sol::this_state s) -> std::tuple<sol::object, sol::object> {
        sol::state_view lua(s);
        const std::string name = check_name(name_obj, "storage.save(name, table)");
        if (data.get_type() != sol::type::table) throw sol::error("storage.save(name, table): the data must be a table");
        Writer w{s.L, {}};
        const Json j = w.table(data.as<sol::table>(), "", 0);
        const std::string text = j.dump(1, '\t');
        if (text.size() > kMaxBytes) {
            return {sol::lua_nil, sol::make_object(lua, std::format("the save is {} bytes; at most {} are allowed",
                                                                    text.size(), kMaxBytes))};
        }
        const fs::path folder = saves_folder(host);
        std::error_code ec;
        fs::create_directories(folder, ec);
        if (ec) return {sol::lua_nil, sol::make_object(lua, std::format("cannot create {}: {}", folder.string(), ec.message()))};
        const fs::path file = folder / (name + ".json");
        const fs::path tmp = folder / (name + ".json.tmp");
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            out << text;
            out.close();
            if (!out) return {sol::lua_nil, sol::make_object(lua, std::format("cannot write {}", tmp.string()))};
        }
        fs::rename(tmp, file, ec);
        if (ec) {
            fs::remove(tmp, ec);
            return {sol::lua_nil, sol::make_object(lua, std::format("cannot replace {}", file.string()))};
        }
        return {sol::make_object(lua, true), sol::lua_nil};
    };

    storage["load"] = [&host](sol::object name_obj, sol::this_state s) -> std::tuple<sol::object, sol::object> {
        sol::state_view lua(s);
        const std::string name = check_name(name_obj, "storage.load(name)");
        const fs::path file = saves_folder(host) / (name + ".json");
        std::error_code ec;
        if (!fs::is_regular_file(file, ec)) return {sol::lua_nil, sol::lua_nil};
        if (fs::file_size(file, ec) > kMaxBytes) {
            return {sol::lua_nil, sol::make_object(lua, std::format("saves/{}.json is larger than {} bytes", name, kMaxBytes))};
        }
        std::ifstream in(file, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        const json::ParseResult r = json::parse(text.str());
        if (!r.ok()) return {sol::lua_nil, sol::make_object(lua, std::format("saves/{}.json: {}", name, r.error))};
        if (!r.value.is_object() && !r.value.is_array()) {
            return {sol::lua_nil, sol::make_object(lua, std::format("saves/{}.json: expected a table", name))};
        }
        return {to_lua(lua, r.value), sol::lua_nil};
    };

    storage["exists"] = [&host](sol::object name_obj) {
        const std::string name = check_name(name_obj, "storage.exists(name)");
        std::error_code ec;
        return fs::is_regular_file(saves_folder(host) / (name + ".json"), ec);
    };

    storage["delete"] = [&host](sol::object name_obj) {
        const std::string name = check_name(name_obj, "storage.delete(name)");
        std::error_code ec;
        return fs::remove(saves_folder(host) / (name + ".json"), ec);
    };

    storage["list"] = [&host](sol::this_state s) {
        sol::state_view lua(s);
        std::vector<std::pair<std::string, std::int64_t>> found;
        std::error_code ec;
        const fs::path folder = saves_folder(host);
        if (fs::is_directory(folder, ec)) {
            for (const auto& entry : fs::directory_iterator(folder, ec)) {
                if (!entry.is_regular_file(ec) || entry.path().extension() != ".json") continue;
                const std::string name = entry.path().stem().string();
                if (!valid_name(name)) continue;
                found.emplace_back(name, unix_seconds(entry.last_write_time(ec)));
            }
        }
        std::sort(found.begin(), found.end());
        sol::table out = lua.create_table(static_cast<int>(found.size()), 0);
        int i = 1;
        for (const auto& [name, modified] : found) {
            out[i++] = lua.create_table_with("name", name, "modified", modified);
        }
        return out;
    };
}

}  // namespace engine::bindings
