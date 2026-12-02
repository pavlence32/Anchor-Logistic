#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "Ship24Client.h"
#include "Ship24Service.h"
#include "Ship24Store.h"
#include "database.h"
#include "models.h"

namespace {

namespace fs = std::filesystem;

fs::path makeTempDbPath() {
    const auto dir = fs::temp_directory_path() /
        ("anchor_ship24_" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    return dir / "logistics.db";
}

void removeDbFiles(const fs::path& path) {
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(path.string() + "-wal", ec);
    fs::remove(path.string() + "-shm", ec);
    fs::remove_all(path.parent_path(), ec);
}

Client makeClient(const std::string& name) {
    return Client(0, name, "+375291112233", "Минск", Coordinates(27.5615, 53.9045));
}

Ship24Event makeEvent(const std::string& id, const std::string& datetime,
                      const std::string& milestone, int order) {
    Ship24Event event;
    event.event_id = id;
    event.occurrence_datetime = datetime;
    event.occurred_at = 1700000000 + order;
    event.order = order;
    event.location = "Минск";
    event.description = "Событие " + id;
    event.status_code = "delivery_test";
    event.status_category = "delivery";
    event.status_milestone = milestone;
    return event;
}

Ship24StoredTracking makeStored(int client_id, const std::string& number,
                                const std::string& tracker_id,
                                const std::string& milestone) {
    Ship24StoredTracking record;
    record.client_id = client_id;
    record.tracking.tracking_number = number;
    record.tracking.tracker_id = tracker_id;
    record.tracking.courier_code = "test-courier";
    record.tracking.status_milestone = milestone;
    record.tracking.status_code = "code_" + milestone;
    record.tracking.status_category = "delivery";
    record.tracking.updated_at = 1700000000;
    record.tracking.events.push_back(
        makeEvent("evt-1", "2024-01-02T10:00:00Z", milestone, 1));
    record.tracking.events.push_back(
        makeEvent("evt-2", "2024-01-01T10:00:00Z", "in_transit", 2));
    return record;
}

class FakeShip24Client final : public IShip24Client {
public:
    bool configured_ = true;
    int calls = 0;
    std::string last_number;
    std::string last_tracker_id;
    Ship24FetchResult next;

    Ship24FetchResult fetchTracking(const std::string& tracking_number,
                                    const std::string& tracker_id) override {
        ++calls;
        last_number = tracking_number;
        last_tracker_id = tracker_id;
        return next;
    }

    bool configured() const override { return configured_; }
};

class LocalServer {
public:
    httplib::Server server;
    std::string url;

    void start() {
        const int port = server.bind_to_any_port("127.0.0.1");
        if (port < 0) throw std::runtime_error("Cannot bind local HTTP server");
        url = "http://127.0.0.1:" + std::to_string(port);
        worker = std::thread([this] { server.listen_after_bind(); });
        server.wait_until_ready();
    }

    void stop() {
        server.stop();
        if (worker.joinable()) worker.join();
    }

    ~LocalServer() { stop(); }

private:
    std::thread worker;
};

const char* kResultsBody = R"JSON(
{
  "data": {
    "trackings": [
      {
        "tracker": {
          "trackerId": "tracker-1",
          "trackingNumber": "ABC123456",
          "courierCode": ["dhl", "us-post"]
        },
        "shipment": {
          "statusMilestone": "delivered",
          "statusCode": "delivery_delivered",
          "statusCategory": "delivery"
        },
        "events": [
          {
            "eventId": "event-2",
            "status": "Delivered to the addressee",
            "occurrenceDatetime": "2024-01-02T10:00:00Z",
            "order": 2,
            "location": "Minsk",
            "statusMilestone": "delivered"
          },
          {
            "eventId": "event-1",
            "occurrenceDatetime": "2024-01-01T09:30:00",
            "statusMilestone": "in_transit"
          }
        ]
      }
    ]
  }
}
)JSON";

}  // namespace

TEST_CASE("Ship24 нормализует трек-номер и отвергает мусор", "[ship24]") {
    CHECK(Ship24Service::normalizeTrackingNumber(" ab-123 / 45 ") ==
          "AB-123/45");
    CHECK_THROWS_AS(Ship24Service::normalizeTrackingNumber("1234"),
                    std::invalid_argument);
    CHECK_THROWS_AS(Ship24Service::normalizeTrackingNumber("ABC 123!"),
                    std::invalid_argument);
    CHECK_THROWS_AS(Ship24Service::normalizeTrackingNumber("-----"),
                    std::invalid_argument);
}

TEST_CASE("Ship24 разбирает успешный ответ с историей событий", "[ship24]") {
    Ship24FetchResult result;
    REQUIRE(Ship24Client::parseResults(kResultsBody, result));
    REQUIRE(result.ok);
    REQUIRE(result.has_results);
    CHECK(result.tracking.tracker_id == "tracker-1");
    CHECK(result.tracking.tracking_number == "ABC123456");
    CHECK(result.tracking.courier_code == "dhl, us-post");
    CHECK(result.tracking.status_milestone == "delivered");
    CHECK(result.tracking.status_code == "delivery_delivered");
    REQUIRE(result.tracking.events.size() == 2);
    CHECK(result.tracking.events[0].event_id == "event-2");
    CHECK(result.tracking.events[0].description ==
          "Delivered to the addressee");
    CHECK(result.tracking.events[0].occurred_at != 0);
    CHECK(result.tracking.events[1].event_id == "event-1");
    CHECK(result.tracking.events[1].location.empty());
}

TEST_CASE("Ship24 принимает пустые и необязательные поля", "[ship24]") {
    const std::string body = R"JSON(
    {"data":{"trackings":[
      {"tracker":{"trackerId":"t","trackingNumber":"ABC12345","courierCode":"dhl"},
       "shipment":{},
       "events":[{"eventId":"e","statusMilestone":"info_received"}]}
    ]}}
    )JSON";
    Ship24FetchResult result;
    REQUIRE(Ship24Client::parseResults(body, result));
    REQUIRE(result.has_results);
    CHECK(result.tracking.status_milestone == "info_received");
    CHECK(result.tracking.courier_code == "dhl");
    REQUIRE(result.tracking.events.size() == 1);
    CHECK(result.tracking.events[0].occurrence_datetime.empty());
    CHECK(result.tracking.events[0].occurred_at == 0);

    Ship24FetchResult empty;
    REQUIRE(Ship24Client::parseResults(
        R"({"data":{"trackings":[]}})", empty));
    CHECK(empty.ok);
    CHECK_FALSE(empty.has_results);

    Ship24FetchResult missing;
    REQUIRE(Ship24Client::parseResults(R"({"data":{}})", missing));
    CHECK(missing.ok);
    CHECK_FALSE(missing.has_results);

    Ship24FetchResult malformed;
    CHECK_FALSE(Ship24Client::parseResults("not-json", malformed));
    CHECK_FALSE(Ship24Client::parseResults(R"({"data":null})", malformed));
}

TEST_CASE("Ship24 разбирает дату в UTC и со смещением", "[ship24]") {
    std::time_t value = 0;
    REQUIRE(Ship24Client::parseOccurrenceDatetime("2024-01-02T03:04:05Z", value));
    std::time_t utc = 0;
    REQUIRE(Ship24Client::parseOccurrenceDatetime("2024-01-02T03:04:05", utc));
    CHECK(value == utc);

    std::time_t plus_two = 0;
    REQUIRE(Ship24Client::parseOccurrenceDatetime(
        "2024-01-02T05:04:05+02:00", plus_two));
    CHECK(plus_two == utc);

    std::time_t invalid = 0;
    CHECK_FALSE(Ship24Client::parseOccurrenceDatetime("02.01.2024", invalid));
}

TEST_CASE("Ship24 классифицирует ошибки API", "[ship24]") {
    const auto unauthorized = Ship24Client::parseApiError(
        401, R"({"errors":[{"code":"unauthorized","message":"bad key"}]})");
    CHECK(unauthorized.kind == Ship24ErrorKind::Unauthorized);
    CHECK(unauthorized.code == "unauthorized");

    const auto rate = Ship24Client::parseApiError(
        429, R"({"errors":[{"code":"rate_limit","message":"slow down"}]})", 30);
    CHECK(rate.kind == Ship24ErrorKind::RateLimited);
    CHECK(rate.retry_after_seconds == 30);

    const auto quota = Ship24Client::parseApiError(
        402, R"({"errors":[{"code":"quota_limit_reached"}]})");
    CHECK(quota.kind == Ship24ErrorKind::QuotaExceeded);

    const auto server = Ship24Client::parseApiError(503, "not json");
    CHECK(server.kind == Ship24ErrorKind::ServiceUnavailable);

    const auto invalid = Ship24Client::parseApiError(200, "not json");
    CHECK(invalid.kind == Ship24ErrorKind::InvalidResponse);
}

TEST_CASE("Ship24 HTTP-клиент создаёт трекер и читает результаты", "[ship24][http]") {
    LocalServer server;
    std::atomic<int> create_calls{0};
    std::atomic<int> result_calls{0};

    server.server.Post(
        "/public/v1/trackers",
        [&](const httplib::Request& request, httplib::Response& response) {
            ++create_calls;
            CHECK(request.get_header_value("Authorization") ==
                  "Bearer test-key");
            const auto body = nlohmann::json::parse(request.body);
            CHECK(body["trackingNumber"] == "ABC123456");
            response.status = 201;
            response.set_content(
                R"({"data":{"tracker":{"trackerId":"tracker-1","trackingNumber":"ABC123456"}}})",
                "application/json");
        });
    server.server.Get(
        "/public/v1/trackers/tracker-1/results",
        [&](const httplib::Request&, httplib::Response& response) {
            ++result_calls;
            response.status = 200;
            response.set_content(kResultsBody, "application/json");
        });
    server.start();

    Ship24Client client("test-key", server.url, 5);
    CHECK(client.configured());
    const Ship24FetchResult result =
        client.fetchTracking("ABC123456", std::string());
    REQUIRE(result.ok);
    REQUIRE(result.has_results);
    CHECK(result.tracker_created);
    CHECK(result.tracking.tracker_id == "tracker-1");
    CHECK(result.tracking.status_milestone == "delivered");
    CHECK(create_calls.load() == 1);
    CHECK(result_calls.load() == 1);
}

TEST_CASE("Ship24 сохраняет trackerId, когда результаты ещё не готовы",
          "[ship24][http]") {
    LocalServer server;
    std::atomic<int> create_calls{0};

    server.server.Post(
        "/public/v1/trackers",
        [&](const httplib::Request&, httplib::Response& response) {
            const int call = ++create_calls;
            const std::string tracker =
                call == 1 ? "pending-1" : "unavailable-1";
            response.status = 201;
            response.set_content(
                R"({"data":{"tracker":{"trackerId":")" + tracker +
                    R"(","trackingNumber":"ABC123456"}}})",
                "application/json");
        });
    server.server.Get(
        "/public/v1/trackers/pending-1/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 200;
            response.set_content(R"({"data":{"trackings":[]}})",
                                 "application/json");
        });
    server.server.Get(
        "/public/v1/trackers/unavailable-1/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 503;
            response.set_content("temporary", "text/plain");
        });
    server.start();

    Ship24Client client("test-key", server.url, 5);

    const auto pending = client.fetchTracking("ABC123456", std::string());
    REQUIRE(pending.ok);
    CHECK(pending.tracker_created);
    CHECK_FALSE(pending.has_results);
    CHECK(pending.tracker_id == "pending-1");
    CHECK(pending.warning.kind == Ship24ErrorKind::NotReady);

    const auto unavailable = client.fetchTracking("ABC123456", std::string());
    REQUIRE(unavailable.ok);
    CHECK(unavailable.tracker_created);
    CHECK_FALSE(unavailable.has_results);
    CHECK(unavailable.tracker_id == "unavailable-1");
    CHECK(unavailable.warning.kind == Ship24ErrorKind::ServiceUnavailable);
}

TEST_CASE("Ship24 HTTP-клиент возвращает типизированные ошибки", "[ship24][http]") {
    LocalServer server;
    server.server.Get(
        "/public/v1/trackers/trk-401/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 401;
            response.set_content(
                R"({"errors":[{"code":"unauthorized","message":"bad key"}]})",
                "application/json");
        });
    server.server.Get(
        "/public/v1/trackers/trk-429/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 429;
            response.set_header("Retry-After", "12");
            response.set_content(
                R"({"errors":[{"code":"rate_limit"}]})",
                "application/json");
        });
    server.server.Get(
        "/public/v1/trackers/trk-500/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 500;
            response.set_content("oops", "text/plain");
        });
    server.server.Get(
        "/public/v1/trackers/trk-json/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 200;
            response.set_content("not-json", "application/json");
        });
    server.start();

    Ship24Client client("test-key", server.url, 5);

    const auto unauthorized =
        client.fetchTracking("ABC123456", "trk-401");
    CHECK_FALSE(unauthorized.ok);
    CHECK(unauthorized.error.kind == Ship24ErrorKind::Unauthorized);

    const auto rate = client.fetchTracking("ABC123456", "trk-429");
    CHECK_FALSE(rate.ok);
    CHECK(rate.error.kind == Ship24ErrorKind::RateLimited);
    CHECK(rate.error.retry_after_seconds == 12);

    const auto server_error =
        client.fetchTracking("ABC123456", "trk-500");
    CHECK_FALSE(server_error.ok);
    CHECK(server_error.error.kind == Ship24ErrorKind::ServiceUnavailable);

    const auto invalid =
        client.fetchTracking("ABC123456", "trk-json");
    CHECK_FALSE(invalid.ok);
    CHECK(invalid.error.kind == Ship24ErrorKind::InvalidResponse);
}

TEST_CASE("Ship24 пересоздаёт только устаревший трекер", "[ship24][http]") {
    LocalServer server;
    std::atomic<int> create_calls{0};

    server.server.Get(
        "/public/v1/trackers/stale/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 404;
            response.set_content(
                R"({"errors":[{"code":"tracker_not_found"}]})",
                "application/json");
        });
    server.server.Post(
        "/public/v1/trackers",
        [&](const httplib::Request&, httplib::Response& response) {
            ++create_calls;
            response.status = 201;
            response.set_content(
                R"({"data":{"tracker":{"trackerId":"fresh","trackingNumber":"ABC123456"}}})",
                "application/json");
        });
    server.server.Get(
        "/public/v1/trackers/fresh/results",
        [](const httplib::Request&, httplib::Response& response) {
            response.status = 200;
            response.set_content(kResultsBody, "application/json");
        });
    server.start();

    Ship24Client client("test-key", server.url, 5);
    const auto result = client.fetchTracking("ABC123456", "stale");
    REQUIRE(result.ok);
    CHECK(result.tracker_created);
    CHECK(result.has_results);
    CHECK(result.tracker_id == "fresh");
    CHECK(create_calls.load() == 1);
}

TEST_CASE("Ship24 разрешает HTTP только для локального сервера", "[ship24]") {
    Ship24Client lookalike("test-key", "http://localhost.evil.example", 1);
    const auto lookalike_result =
        lookalike.fetchTracking("ABC123456", std::string());
    CHECK_FALSE(lookalike_result.ok);
    CHECK(lookalike_result.error.kind == Ship24ErrorKind::Network);

    Ship24Client userinfo("test-key", "http://localhost@evil.example", 1);
    const auto userinfo_result =
        userinfo.fetchTracking("ABC123456", std::string());
    CHECK_FALSE(userinfo_result.ok);
    CHECK(userinfo_result.error.kind == Ship24ErrorKind::Network);

    Ship24Client insecure("test-key", "http://api.ship24.com", 1);
    const auto insecure_result =
        insecure.fetchTracking("ABC123456", std::string());
    CHECK_FALSE(insecure_result.ok);
    CHECK(insecure_result.error.kind == Ship24ErrorKind::Network);
}

TEST_CASE("Ship24 без ключа не делает сетевых запросов", "[ship24]") {
    Ship24Client client("");
    CHECK_FALSE(client.configured());
    const auto result = client.fetchTracking("ABC123456", std::string());
    CHECK_FALSE(result.ok);
    CHECK(result.error.kind == Ship24ErrorKind::MissingApiKey);
}

TEST_CASE("Ship24 сохраняет историю после переоткрытия SQLite", "[ship24][database]") {
    const auto path = makeTempDbPath();
    {
        Database db(path.string());
        REQUIRE(db.isOpen());
        const int client_id = db.AddClient(makeClient("Иван"));
        REQUIRE(client_id > 0);

        const Ship24StoredTracking record =
            makeStored(client_id, "ABC123456", "tracker-1", "delivered");
        REQUIRE(db.SaveShip24Tracking(record));
    }

    {
        Database db(path.string());
        REQUIRE(db.isOpen());
        const auto loaded = db.GetShip24Tracking(1, "ABC123456");
        REQUIRE(loaded.has_value());
        CHECK(loaded->client_id == 1);
        CHECK(loaded->tracking.tracker_id == "tracker-1");
        CHECK(loaded->tracking.status_milestone == "delivered");
        CHECK(loaded->tracking.courier_code == "test-courier");
        REQUIRE(loaded->tracking.events.size() == 2);
        CHECK(loaded->tracking.events[0].event_id == "evt-1");
    }
    removeDbFiles(path);
}

TEST_CASE("Ship24 не дублирует события при повторном сохранении", "[ship24][database]") {
    const auto path = makeTempDbPath();
    {
        Database db(path.string());
        const int client_id = db.AddClient(makeClient("Иван"));
        REQUIRE(client_id > 0);

        Ship24StoredTracking record =
            makeStored(client_id, "ABC123456", "tracker-1", "in_transit");
        REQUIRE(db.SaveShip24Tracking(record));

        record.tracking.status_milestone = "delivered";
        record.tracking.events[0].description = "Обновлённое событие";
        REQUIRE(db.SaveShip24Tracking(record));

        const auto loaded = db.GetShip24Tracking(client_id, "ABC123456");
        REQUIRE(loaded.has_value());
        CHECK(loaded->tracking.status_milestone == "delivered");
        REQUIRE(loaded->tracking.events.size() == 2);
        CHECK(loaded->tracking.events[0].description == "Обновлённое событие");
    }
    removeDbFiles(path);
}

TEST_CASE("Ship24 изолирует данные разных аккаунтов", "[ship24][database]") {
    const auto path = makeTempDbPath();
    {
        Database db(path.string());
        const int first = db.AddClient(makeClient("Иван"));
        const int second = db.AddClient(makeClient("Пётр"));
        REQUIRE(first > 0);
        REQUIRE(second > 0);

        REQUIRE(db.SaveShip24Tracking(
            makeStored(first, "SAME12345", "tracker-first", "delivered")));
        REQUIRE(db.SaveShip24Tracking(
            makeStored(second, "SAME12345", "tracker-second", "in_transit")));

        const auto first_list = db.GetShip24Trackings(first);
        const auto second_list = db.GetShip24Trackings(second);
        REQUIRE(first_list.size() == 1);
        REQUIRE(second_list.size() == 1);
        CHECK(first_list[0].client_id == first);
        CHECK(first_list[0].tracking.tracker_id == "tracker-first");
        CHECK(second_list[0].client_id == second);
        CHECK(second_list[0].tracking.tracker_id == "tracker-second");
        CHECK_FALSE(db.GetShip24Tracking(first, "UNKNOWN123").has_value());
    }
    removeDbFiles(path);
}

TEST_CASE("Ship24 миграция старой базы не удаляет данные", "[ship24][database]") {
    const auto path = makeTempDbPath();
    {
        sqlite3* raw = nullptr;
        REQUIRE(sqlite3_open(path.string().c_str(), &raw) == SQLITE_OK);
        const char* old_schema = R"SQL(
            PRAGMA foreign_keys = ON;
            CREATE TABLE clients (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                name TEXT NOT NULL,
                phone TEXT NOT NULL,
                address TEXT NOT NULL,
                longitude REAL NOT NULL,
                latitude REAL NOT NULL
            );
            CREATE TABLE warehouse_items (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                client_id INTEGER NOT NULL,
                tracking_number TEXT NOT NULL UNIQUE,
                weight_kg INTEGER NOT NULL,
                registered_at INTEGER NOT NULL,
                arrives_at INTEGER NOT NULL,
                order_id INTEGER
            );
            CREATE TABLE orders (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                client_id INTEGER NOT NULL,
                courier_id INTEGER,
                weight_kg REAL NOT NULL,
                transport TEXT NOT NULL,
                status TEXT NOT NULL,
                created_at INTEGER NOT NULL
            );
            INSERT INTO clients (name, phone, address, longitude, latitude)
                VALUES ('Старый клиент', '+375291112233', 'Минск', 27.5, 53.9);
            INSERT INTO warehouse_items
                (client_id, tracking_number, weight_kg, registered_at, arrives_at)
                VALUES (1, 'OLD12345', 3, 100, 200);
            INSERT INTO orders
                (client_id, weight_kg, transport, status, created_at)
                VALUES (1, 3.5, 'Car', 'Created', 150);
        )SQL";
        char* error = nullptr;
        REQUIRE(sqlite3_exec(raw, old_schema, nullptr, nullptr, &error) ==
                SQLITE_OK);
        sqlite3_free(error);
        sqlite3_close(raw);
    }

    {
        Database db(path.string());
        REQUIRE(db.isOpen());
        const auto client = db.GetClient(1);
        REQUIRE(client.has_value());
        CHECK(client->Get_name() == "Старый клиент");
        const auto items = db.GetWarehouseItems(1);
        REQUIRE(items.size() == 1);
        CHECK(items[0].tracking_number == "OLD12345");

        const auto order = db.GetOrder(1);
        REQUIRE(order.has_value());
        CHECK(order->Get_client_id() == 1);
        CHECK(order->Get_weight_kg() == 3.5);
        CHECK(order->Get_status() == OrderStatus::Created);
        CHECK(order->Get_destination_address() == "Минск");

        // Новые таблицы созданы миграцией и готовы к работе.
        REQUIRE(db.SaveShip24Tracking(
            makeStored(1, "NEW12345", "tracker-new", "info_received")));
        CHECK(db.GetShip24Tracking(1, "NEW12345").has_value());
    }
    removeDbFiles(path);
}

TEST_CASE("Ship24 сервис отвергает некорректный номер до сетевого запроса",
          "[ship24][service]") {
    const auto path = makeTempDbPath();
    {
        Database db(path.string());
        const int client_id = db.AddClient(makeClient("Иван"));
        REQUIRE(client_id > 0);
        DatabaseShip24Store store(db);
        FakeShip24Client fake;

        Ship24Service service(fake, store);
        const auto result = service.update(client_id, "1234");
        CHECK_FALSE(result.ok);
        CHECK(result.error.kind == Ship24ErrorKind::InvalidTrackingNumber);
        CHECK(fake.calls == 0);
    }
    removeDbFiles(path);
}

TEST_CASE("Ship24 сервис переиспользует trackerId и сохраняет результат",
          "[ship24][service]") {
    const auto path = makeTempDbPath();
    {
        Database db(path.string());
        const int client_id = db.AddClient(makeClient("Иван"));
        REQUIRE(client_id > 0);
        DatabaseShip24Store store(db);
        FakeShip24Client fake;

        fake.next.ok = true;
        fake.next.has_results = true;
        fake.next.tracker_created = true;
        fake.next.tracker_id = "tracker-1";
        fake.next.tracking = makeStored(client_id, "ABC123456", "tracker-1",
                                        "in_transit")
                                 .tracking;

        Ship24Service service(fake, store);
        const auto first = service.update(client_id, " abc123456 ");
        REQUIRE(first.ok);
        CHECK(fake.last_number == "ABC123456");
        CHECK(fake.last_tracker_id.empty());

        fake.next.tracker_created = false;
        const auto second = service.update(client_id, "ABC123456");
        REQUIRE(second.ok);
        CHECK(fake.last_tracker_id == "tracker-1");

        const auto stored = service.find(client_id, "ABC123456");
        REQUIRE(stored.has_value());
        CHECK(stored->tracking.tracker_id == "tracker-1");
        CHECK(stored->tracking.status_milestone == "in_transit");
    }
    removeDbFiles(path);
}

TEST_CASE("Ship24 при ошибке не стирает сохранённую историю",
          "[ship24][service]") {
    const auto path = makeTempDbPath();
    {
        Database db(path.string());
        const int client_id = db.AddClient(makeClient("Иван"));
        REQUIRE(client_id > 0);
        DatabaseShip24Store store(db);
        FakeShip24Client fake;

        fake.next.ok = true;
        fake.next.has_results = true;
        fake.next.tracker_id = "tracker-1";
        fake.next.tracking = makeStored(client_id, "ABC123456", "tracker-1",
                                        "delivered")
                                 .tracking;
        Ship24Service service(fake, store);
        REQUIRE(service.update(client_id, "ABC123456").ok);

        fake.next = Ship24FetchResult{};
        fake.next.ok = false;
        fake.next.error.kind = Ship24ErrorKind::Network;
        const auto failed = service.update(client_id, "ABC123456");
        CHECK_FALSE(failed.ok);
        CHECK(failed.error.kind == Ship24ErrorKind::Network);

        const auto stored = service.find(client_id, "ABC123456");
        REQUIRE(stored.has_value());
        CHECK(stored->tracking.status_milestone == "delivered");
        CHECK(stored->tracking.events.size() == 2);
    }
    removeDbFiles(path);
}

TEST_CASE("Ship24 сохраняет трекер без результатов, не выдавая его за обновление",
          "[ship24][service]") {
    const auto path = makeTempDbPath();
    {
        Database db(path.string());
        const int client_id = db.AddClient(makeClient("Иван"));
        REQUIRE(client_id > 0);
        DatabaseShip24Store store(db);

        Ship24StoredTracking existing =
            makeStored(client_id, "ABC123456", "tracker-old", "in_transit");
        existing.tracking.updated_at = 1700000000;
        REQUIRE(db.SaveShip24Tracking(existing));

        FakeShip24Client fake;
        fake.next.ok = true;
        fake.next.has_results = false;
        fake.next.tracker_created = true;
        fake.next.tracker_id = "tracker-new";
        fake.next.tracking.tracking_number = "ABC123456";
        fake.next.warning.kind = Ship24ErrorKind::NotReady;

        Ship24Service service(fake, store);
        const auto result = service.update(client_id, "ABC123456");
        REQUIRE(result.ok);
        CHECK_FALSE(result.has_results);
        CHECK(result.tracker_created);
        CHECK(result.warning.kind == Ship24ErrorKind::NotReady);

        const auto stored = service.find(client_id, "ABC123456");
        REQUIRE(stored.has_value());
        CHECK(stored->tracking.tracker_id == "tracker-new");
        CHECK(stored->tracking.status_milestone == "in_transit");
        CHECK(stored->tracking.events.size() == 2);
        CHECK(stored->tracking.updated_at == 1700000000);

        const auto fresh = service.update(client_id, "NEW12345");
        REQUIRE(fresh.ok);
        CHECK_FALSE(fresh.has_results);
        const auto fresh_stored = service.find(client_id, "NEW12345");
        REQUIRE(fresh_stored.has_value());
        CHECK(fresh_stored->tracking.updated_at == 0);
        CHECK(fresh_stored->tracking.events.empty());
    }
    removeDbFiles(path);
}
