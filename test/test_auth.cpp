#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <string>

#include "auth.h"
#include "database.h"
#include "test_fakes.h"

using namespace test_support;

namespace {
const std::string password = "Correct-horse-42";
Client account(const std::string& phone = "+375291112233") {
    return Client(0, "Павел", phone, "Минск", Coordinates(27.56, 53.90));
}

struct TempDatabase {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("anchor_auth_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".db");
    ~TempDatabase() {
        std::filesystem::remove(path);
        std::filesystem::remove(path.string() + "-journal");
        std::filesystem::remove(path.string() + "-wal");
        std::filesystem::remove(path.string() + "-shm");
    }
};
}

TEST_CASE("Пароли хешируются с уникальной солью и проверяются без потери символов", "[auth]") {
    const auto first = auth::hashPassword(password);
    const auto second = auth::hashPassword(password);
    CHECK(first != second);
    CHECK(first.find(password) == std::string::npos);
    CHECK(auth::verifyPassword(password, first));
    CHECK(auth::verifyPassword(password, second));
    CHECK_FALSE(auth::verifyPassword("correct-horse-42", first));
    CHECK_FALSE(auth::verifyPassword(password + " ", first));
    CHECK_FALSE(auth::verifyPassword("short", first));
    CHECK_FALSE(auth::verifyPassword(std::string(129, 'a'), first));
    CHECK_FALSE(auth::verifyPassword(password, ""));
    CHECK_FALSE(auth::verifyPassword(password, "pbkdf2-sha256$1$bad$hash"));
    auto corrupted = first;
    corrupted.back() = 'z';
    CHECK_FALSE(auth::verifyPassword(password, corrupted));
    corrupted = first;
    corrupted[20] = 'z';
    CHECK_FALSE(auth::verifyPassword(password, corrupted));
    const std::string unicode_password = "Пароль 123";
    CHECK(auth::verifyPassword(unicode_password, auth::hashPassword(unicode_password)));
    const std::string spaces = "  secret  ";
    CHECK(auth::verifyPassword(spaces, auth::hashPassword(spaces)));
    std::string temporary = password;
    auth::clearPassword(temporary);
    CHECK(temporary.empty());
    auth::clearPassword(temporary);
}

TEST_CASE("Логин и пароль имеют явные ограничения", "[auth]") {
    CHECK(auth::normalizeLogin("PaVel_32.Test-1") == "pavel_32.test-1");
    for (const std::string login : {"", "ab", "логин", "bad login", "' OR 1=1 --"})
        CHECK_THROWS_AS(auth::normalizeLogin(login), std::invalid_argument);
    CHECK_THROWS_AS(auth::normalizeLogin(std::string(33, 'a')), std::invalid_argument);
    CHECK_NOTHROW(auth::normalizeLogin(std::string(32, 'a')));
    CHECK_THROWS_AS(auth::hashPassword("short"), std::invalid_argument);
    CHECK_THROWS_AS(auth::hashPassword(std::string(129, 'a')), std::invalid_argument);
    CHECK_NOTHROW(auth::validatePassword(std::string(128, 'a')));
}

TEST_CASE("Регистрация аккаунта и вход требуют правильного пароля", "[auth][service]") {
    FakeRepository repo;
    StubGeocoder geocoder;
    StubRouteProvider router;
    LogisticService service(repo, geocoder, router);
    const int id = service.registerAccount("Павел", "+375291112233", "Минск", "PaVel", password);
    REQUIRE(id > 0);
    Client client;
    REQUIRE(service.authenticate("PAVEL", password, client));
    CHECK(client.Get_id() == id);
    CHECK(client.Get_name() == "Павел");
    CHECK_FALSE(service.authenticate("pavel", "wrong-password", client));
    CHECK(client.Get_id() == 0);
    CHECK_FALSE(service.authenticate("missing", password, client));
    CHECK_FALSE(service.authenticate(std::to_string(id), password, client));
    CHECK_FALSE(service.authenticate("pavel", "", client));
    CHECK_FALSE(service.authenticate("' OR 1=1 --", password, client));
    ClientCredentials stored;
    REQUIRE(repo.findCredentials("pavel", stored));
    CHECK(stored.password_hash != password);
    CHECK(stored.client_id == id);
}

TEST_CASE("Ошибки регистрации не создают частичный аккаунт и не вызывают геокодирование", "[auth][service]") {
    FakeRepository repo;
    StubGeocoder geocoder;
    StubRouteProvider router;
    LogisticService service(repo, geocoder, router);
    service.registerAccount("Павел", "+375291112233", "Минск", "pavel", password);
    const int calls = geocoder.calls;
    CHECK_THROWS_AS(service.registerAccount("Другой", "+375291112234", "Минск", "PAVEL", password),
                    std::invalid_argument);
    CHECK_THROWS_AS(service.registerAccount("Другой", "00375 (29) 111-22-33", "Минск", "other", password),
                    std::invalid_argument);
    CHECK_THROWS_AS(service.registerAccount("Другой", "+375291112234", "Минск", "other", "short"),
                    std::invalid_argument);
    CHECK_THROWS_AS(service.registerAccount("", "+375291112234", "Минск", "other", password),
                    std::invalid_argument);
    CHECK(geocoder.calls == calls);
    CHECK(repo.clientCount() == 1);
    geocoder.succeeds = false;
    CHECK_THROWS_AS(service.registerAccount("Другой", "+375291112234", "Минск", "other", password),
                    std::runtime_error);
    CHECK(repo.clientCount() == 1);
    const Coordinates known(27, 53);
    CHECK(service.registerAccount("Другой", "+375291112234", "Минск", "other", password, &known) > 0);
    CHECK(geocoder.calls == calls + 1);
}

TEST_CASE("SQLite сохраняет учётные данные атомарно и запрещает дубли логинов", "[auth][database]") {
    Database db(":memory:");
    const auto hash = auth::hashPassword(password);
    const int id = db.AddClientWithCredentials(account(), {0, "PaVel", hash});
    REQUIRE(id > 0);
    auto credentials = db.GetCredentials("PAVEL");
    REQUIRE(credentials);
    CHECK(credentials->login == "pavel");
    CHECK(credentials->client_id == id);
    CHECK(auth::verifyPassword(password, credentials->password_hash));
    CHECK_THROWS_AS(db.AddClientWithCredentials(account("+375291112234"), {0, "pavel", hash}),
                    std::invalid_argument);
    CHECK(db.GetAllClients().size() == 1);
    CHECK_THROWS_AS(db.AddClientWithCredentials(account(), {0, "other", hash}), std::invalid_argument);
    CHECK_FALSE(db.GetCredentials("other"));
    CHECK_FALSE(db.GetCredentials("' OR 1=1 --"));
    CHECK_THROWS_AS(db.AddClientWithCredentials(account("+375291112234"), {0, "!", hash}),
                    std::invalid_argument);
    CHECK(db.GetAllClients().size() == 1);
    CHECK_THROWS(db.InitializeCredentials(id, "replacement", password));
    CHECK_FALSE(db.GetCredentials("replacement"));
    CHECK_THROWS_AS(db.InitializeCredentials(9999, "unknown", password), std::invalid_argument);
    CHECK(db.DeleteClient(id));
    CHECK_FALSE(db.GetCredentials("pavel"));
    CHECK(db.AddClientWithCredentials(account(), {0, "pavel", hash}) > 0);
}

TEST_CASE("Старая база получает авторизацию без удаления клиентов и товаров", "[auth][database][migration]") {
    TempDatabase temp;
    sqlite3* old = nullptr;
    REQUIRE(sqlite3_open(temp.path.string().c_str(), &old) == SQLITE_OK);
    const int result = sqlite3_exec(old,
        "CREATE TABLE clients (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, "
        "phone TEXT NOT NULL, address TEXT NOT NULL, longitude REAL NOT NULL, latitude REAL NOT NULL);"
        "INSERT INTO clients VALUES (42, 'Legacy', '+375291112233', 'Minsk', 27.56, 53.90);",
        nullptr, nullptr, nullptr);
    sqlite3_close(old);
    REQUIRE(result == SQLITE_OK);
    int item_id;
    {
        Database db(temp.path.string());
        REQUIRE(db.GetClient(42));
        CHECK_FALSE(db.GetCredentials("legacy"));
        WarehouseItem item;
        item.client_id = 42;
        item.tracking_number = "AL123456789BY";
        item.weight_kg = 2;
        item.registered_at = std::time(nullptr);
        item.arrives_at = item.registered_at;
        item_id = db.AddWarehouseItem(item);
        db.InitializeCredentials(42, "Legacy", password);
    }
    {
        Database db(temp.path.string());
        REQUIRE(db.GetClient(42));
        CHECK(db.GetClient(42)->Get_name() == "Legacy");
        const auto credentials = db.GetCredentials("LEGACY");
        REQUIRE(credentials);
        CHECK(credentials->client_id == 42);
        CHECK(auth::verifyPassword(password, credentials->password_hash));
        const auto items = db.GetWarehouseItems(42);
        REQUIRE(items.size() == 1);
        CHECK(items[0].id == item_id);
        CHECK_THROWS(db.InitializeCredentials(42, "takeover", "another-password"));
        CHECK_FALSE(db.GetCredentials("takeover"));
    }
}
