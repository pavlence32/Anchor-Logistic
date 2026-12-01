#include <catch2/catch_test_macros.hpp>
#include <httplib.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "AddressSuggestions.h"
#include "GeocodingService.h"
#include "RoutingService.h"

using namespace std::chrono_literals;

namespace {
// Реальные HTTP-запросы к локальному серверу: интернет и публичные API не нужны.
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
}

TEST_CASE("Геокодер отправляет адрес и обрабатывает ответы HTTP", "[http][geocoding]") {
    LocalServer local;
    std::atomic<int> mode{0};
    local.server.Get("/search", [&](const httplib::Request& request, httplib::Response& response) {
        if (request.get_param_value("q") != "Минск, Ленина 1" ||
            request.has_param("countrycodes") ||
            request.get_param_value("accept-language") != "en" ||
            request.get_param_value("format") != "json" ||
            request.get_header_value("User-Agent") != "Anchor-tests") {
            response.status = 400;
        } else if (mode == 1) {
            response.status = 503;
        } else {
            response.set_content(mode == 2 ? "[]" : R"([{"lon":"27.5","lat":"53.9"}])",
                                 "application/json");
        }
    });
    local.start();
    GeocodingService service("Anchor-tests", local.url, 1, 5ms);
    Coordinates coordinates;
    REQUIRE(service.geocode("Минск, Ленина 1", coordinates));
    CHECK(coordinates.longitude == 27.5);
    CHECK(coordinates.latitude == 53.9);
    mode = 1;
    CHECK_FALSE(service.geocode("Минск, Ленина 1", coordinates));
    CHECK(service.lastError().find("503") != std::string::npos);
    mode = 2;
    CHECK_FALSE(service.geocode("Минск, Ленина 1", coordinates));
    CHECK(service.lastError() == "Адрес не найден");
    mode = 0;
    CHECK(service.geocode("Минск, Ленина 1", coordinates));
    CHECK(service.lastError().empty());
    CHECK_FALSE(service.geocode("", coordinates));
    local.stop();
    CHECK_FALSE(service.geocode("Минск, Ленина 1", coordinates));
    CHECK(service.lastError().find("подключиться") != std::string::npos);
}

TEST_CASE("OSRM получает координаты в правильном порядке и сообщает ошибки", "[http][routing]") {
    LocalServer local;
    std::atomic<int> mode{0};
    local.server.Get("/route/.*", [&](const httplib::Request& request, httplib::Response& response) {
        if (request.path != "/route/v1/driving/27.500000,53.900000;30.900000,52.400000" ||
            request.get_param_value("overview") != "simplified" ||
            request.get_param_value("geometries") != "geojson") {
            response.status = 400;
        } else if (mode == 1) {
            response.status = 429;
        } else {
            response.set_content(mode == 2 ? "{}" :
                R"({"code":"Ok","routes":[{"distance":1000,"duration":120}]})", "application/json");
        }
    });
    local.start();
    RoutingService service(local.url, 1);
    RouteResult route;
    const Coordinates from(27.5, 53.9), to(30.9, 52.4);
    REQUIRE(service.getRoute(from, to, route));
    CHECK(route.distance_m == 1000);
    CHECK(route.duration_s == 120);
    mode = 1;
    CHECK_FALSE(service.getRoute(from, to, route));
    CHECK(service.lastError().find("429") != std::string::npos);
    mode = 2;
    CHECK_FALSE(service.getRoute(from, to, route));
    CHECK(service.lastError().find("не найден") != std::string::npos);
    mode = 0;
    CHECK(service.getRoute(from, to, route));
    CHECK(service.lastError().empty());
    local.stop();
    CHECK_FALSE(service.getRoute(from, to, route));
    CHECK(service.lastError().find("подключиться") != std::string::npos);
}

TEST_CASE("Photon возвращает подсказки и поднимает совпадения regex", "[http][addresses]") {
    LocalServer local;
    std::atomic<int> mode{0};
    local.server.Get("/api/", [&](const httplib::Request& request, httplib::Response& response) {
        if (request.get_param_value("q") != "минск лен" ||
            request.get_param_value("limit") != "7" ||
            request.get_param_value("lang") != "en" || request.has_param("bbox") ||
            request.has_param("lat") || request.has_param("lon") ||
            request.get_header_value("Accept-Language") != "en") {
            response.status = 400;
        } else if (mode == 1) {
            response.status = 500;
        } else {
            response.set_content(R"({"features":[
              {"properties":{"city":"Гомель"},"geometry":{"coordinates":[30.9,52.4]}},
              {"properties":{"city":"Минск","street":"Ленина"},"geometry":{"coordinates":[27.5,53.9]}}
            ]})", "application/json");
        }
    });
    local.start();
    const auto result = AddressSuggestions::search("минск лен", local.url);
    REQUIRE(result.error.empty());
    REQUIRE(result.addresses.size() == 2);
    CHECK(result.addresses[0].label == "Минск, Ленина");
    CHECK(result.addresses[0].coordinates.longitude == 27.5);
    mode = 1;
    CHECK_FALSE(AddressSuggestions::search("минск лен", local.url).error.empty());
    local.stop();
    CHECK_FALSE(AddressSuggestions::search("минск лен", local.url).error.empty());
}

TEST_CASE("HTTP-сервисы отклоняют некорректные настройки", "[http]") {
    REQUIRE_THROWS_AS(GeocodingService(""), std::invalid_argument);
    REQUIRE_THROWS_AS(GeocodingService("test", ""), std::invalid_argument);
    REQUIRE_THROWS_AS(GeocodingService("test", "http://localhost", 0), std::invalid_argument);
    REQUIRE_THROWS_AS(GeocodingService("test", "http://localhost", 1, -1ms), std::invalid_argument);
    REQUIRE_THROWS_AS(RoutingService(""), std::invalid_argument);
    REQUIRE_THROWS_AS(RoutingService("http://localhost", 0), std::invalid_argument);
}

TEST_CASE("Повреждённые значения координат и маршрутов отклоняются", "[geocoding][routing]") {
    Coordinates coordinates;
    CHECK(GeocodingService::parseResponse(R"([{"lat":53.9,"lon":27.5}])", coordinates));
    CHECK_FALSE(GeocodingService::parseResponse(R"([{"lat":"53.9xxx","lon":27}])", coordinates));
    CHECK_FALSE(GeocodingService::parseResponse(R"([{"lat":"oops","lon":27}])", coordinates));
    CHECK_FALSE(GeocodingService::parseResponse(R"([{"lat":null,"lon":27}])", coordinates));
    RouteResult route;
    CHECK_FALSE(RoutingService::parseResponse(R"({"code":"Ok","routes":[{}]})", route));
    CHECK_FALSE(RoutingService::parseResponse(R"({"code":"Ok","routes":[{"distance":"oops","duration":2}]})", route));
    CHECK_FALSE(AddressSuggestions::matches(std::string(1, '\xff'), "Минск"));
}
