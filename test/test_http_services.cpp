#include <catch2/catch_test_macros.hpp>
#include <httplib.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "AddressSuggestions.h"
#include "GeocodingService.h"
#include "RoutingService.h"
#include "TrackingService.h"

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
            request.get_param_value("accept-language") != "ru" ||
            request.get_header_value("Accept-Language") != "ru" ||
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
            request.get_param_value("lang") != "default" || request.has_param("bbox") ||
            request.has_param("lat") || request.has_param("lon") ||
            request.has_header("Accept-Language")) {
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

TEST_CASE("Поиск по организации работает с отдельной строкой уточнения", "[http][addresses]") {
    LocalServer local;
    local.server.Get("/api/", [](const httplib::Request&, httplib::Response& response) {
        response.set_content(R"({"features":[
            {"properties":{"city":"Мінск","street":"Ленина","name":"Магазин"},
             "geometry":{"coordinates":[27.56,53.90]}},
            {"properties":{"city":"Мінск","street":"Сурганава","name":"Минсктранс"},
             "geometry":{"coordinates":[27.59,53.92]}}
        ]})", "application/json");
    });
    local.start();
    const auto result = AddressSuggestions::search("Минсктранс", local.url);
    REQUIRE(result.error.empty());
    REQUIRE(result.addresses.size() == 2);
    CHECK(result.addresses[0].label == "Мінск, Сурганава");
    CHECK(result.addresses[0].detail == "Минсктранс");
    CHECK(result.addresses[0].coordinates.longitude == 27.59);
}

TEST_CASE("Русское название запрашивается по ID выбранного места и кэшируется", "[http][addresses][localization]") {
    LocalServer local;
    std::atomic<int> requests{0};
    std::atomic<int> mode{0};
    local.server.Get("/lookup", [&](const httplib::Request& request, httplib::Response& response) {
        ++requests;
        if (request.get_param_value("osm_ids") != "W330429129" ||
            request.get_param_value("accept-language") != "ru" ||
            request.get_param_value("addressdetails") != "1" ||
            request.get_param_value("format") != "jsonv2" ||
            request.get_header_value("Accept-Language") != "ru" ||
            request.get_header_value("User-Agent") != GeocodingService::default_user_agent ||
            request.has_param("q")) {
            response.status = 400;
        } else if (mode == 1) {
            response.status = 503;
        } else {
            response.set_content(mode == 2 ? "[]" : R"([
                {"osm_type":"way","osm_id":330429129,"name":"Минсктранс",
                 "address":{"road":"улица Сурганова","city":"Минск","country":"Беларусь"}}
            ])", "application/json");
        }
    });
    local.start();
    AddressSuggestion source{"Мінск, вуліца Сурганава 12, Беларусь", Coordinates(27.59, 53.92), {}};
    source.osm_type = "W";
    source.osm_id = 330429129;
    source.house_number = "12";
    mode = 1;
    CHECK_FALSE(AddressSuggestions::localizeRussian(source, local.url).error.empty());
    mode = 2;
    CHECK_FALSE(AddressSuggestions::localizeRussian(source, local.url).error.empty());
    mode = 0;
    const auto result = AddressSuggestions::localizeRussian(source, local.url);
    REQUIRE(result.error.empty());
    REQUIRE(result.addresses.size() == 1);
    CHECK(result.addresses[0].label == "Минск, улица Сурганова 12, Беларусь");
    CHECK(result.addresses[0].coordinates.longitude == source.coordinates.longitude);
    CHECK(requests == 3);
    local.stop();
    source.coordinates = Coordinates(27.60, 53.93);
    const auto cached = AddressSuggestions::localizeRussian(source, local.url);
    REQUIRE(cached.addresses.size() == 1);
    CHECK(cached.addresses[0].label == result.addresses[0].label);
    CHECK(cached.addresses[0].coordinates.longitude == 27.60);
    CHECK(cached.addresses[0].coordinates.latitude == 53.93);
    CHECK(requests == 3);
    // Для другого объекта сеть недоступна: исходный адрес остаётся у вызывающего.
    source.osm_id = 9999;
    CHECK_FALSE(AddressSuggestions::localizeRussian(source, local.url).error.empty());
    source.osm_type = "invalid";
    CHECK_FALSE(AddressSuggestions::localizeRussian(source, local.url).error.empty());
    CHECK(source.label == "Мінск, вуліца Сурганава 12, Беларусь");
}

TEST_CASE("HTTP-сервисы отклоняют некорректные настройки", "[http]") {
    REQUIRE_THROWS_AS(GeocodingService(""), std::invalid_argument);
    REQUIRE_THROWS_AS(GeocodingService("test", ""), std::invalid_argument);
    REQUIRE_THROWS_AS(GeocodingService("test", "http://localhost", 0), std::invalid_argument);
    REQUIRE_THROWS_AS(GeocodingService("test", "http://localhost", 1, -1ms), std::invalid_argument);
    REQUIRE_THROWS_AS(RoutingService(""), std::invalid_argument);
    REQUIRE_THROWS_AS(RoutingService("http://localhost", 0), std::invalid_argument);
    REQUIRE_THROWS_AS(TrackingService("key", ""), std::invalid_argument);
    REQUIRE_THROWS_AS(TrackingService("key", "http://localhost", 0), std::invalid_argument);
    REQUIRE_THROWS_AS(TrackingService("key", "http://localhost", 1, ""), std::invalid_argument);
}

TEST_CASE("17TRACK регистрирует треки и разбирает статусы отправлений", "[http][tracking]") {
    LocalServer local;
    std::atomic<int> mode{0};

    local.server.Post("/track/v2.2/register",
                      [&](const httplib::Request& req, httplib::Response& res) {
        if (req.get_header_value("17token") != "secret-key" ||
            req.get_header_value("User-Agent") != "Anchor-Track-Test") {
            res.status = 401;
            return;
        }
        if (mode == 1) {
            res.status = 502;
        } else if (mode == 2) {
            // Код -18019901: трек уже зарегистрирован в аккаунте 17TRACK.
            res.set_content(R"({
                "code": 0,
                "data": {
                    "accepted": [],
                    "rejected": [{
                        "number": "RR123456789BY",
                        "error": {"code": -18019901, "message": "Already registered"}
                    }]
                }
            })", "application/json");
        } else if (mode == 3) {
            res.set_content(R"({
                "code": 0,
                "data": {
                    "accepted": [],
                    "rejected": [{
                        "number": "BAD00001",
                        "error": {"code": -18019903, "message": "Carrier cannot be detected"}
                    }]
                }
            })", "application/json");
        } else {
            res.set_content(R"({
                "code": 0,
                "data": {"accepted": [{"number": "RR123456789BY", "carrier": 2051}], "rejected": []}
            })", "application/json");
        }
    });

    local.server.Post("/track/v2.2/gettrackinfo",
                      [&](const httplib::Request& req, httplib::Response& res) {
        if (req.get_header_value("17token") != "secret-key") {
            res.status = 401;
            return;
        }
        if (mode == 1) {
            res.status = 500;
        } else if (mode == 2) {
            res.set_content(R"({
                "code": 0,
                "data": {
                    "accepted": [{
                        "number": "RR123456789BY",
                        "carrier": 2051,
                        "track_info": {
                            "latest_status": {"status": "Delivered"},
                            "misc_info": {"weight_raw": "1500 g"},
                            "tracking": {
                                "providers": [{
                                    "provider": {"name": ""},
                                    "events": [{
                                        "time_iso": "2026-12-09T14:20:00+03:00",
                                        "description": "Вручено адресату",
                                        "address": {"city": "Минск"}
                                    }]
                                }]
                            }
                        }
                    }],
                    "rejected": []
                }
            })", "application/json");
        } else if (mode == 3) {
            res.set_content(R"({
                "code": 0,
                "data": {
                    "accepted": [],
                    "rejected": [{
                        "number": "RR123456789BY",
                        "error": {"code": -18019902, "message": "Please register first"}
                    }]
                }
            })", "application/json");
        } else {
            res.set_content(R"({
                "code": 0,
                "data": {
                    "accepted": [{
                        "number": "RR123456789BY",
                        "carrier": 2051,
                        "track_info": {
                            "latest_status": {"status": "InTransit"},
                            "misc_info": {"weight_raw": "2.4 kg"},
                            "latest_event": {
                                "time_iso": "2026-12-08T09:15:00+03:00",
                                "description": "Покинуло место международного обмена",
                                "address": {"city": "Минск", "country": "BY"}
                            },
                            "tracking": {
                                "providers": [{
                                    "provider": {"name": "Belpost"}
                                }]
                            }
                        }
                    }],
                    "rejected": []
                }
            })", "application/json");
        }
    });

    local.start();

    TrackingService unconfigured("", local.url, 1, "Anchor-Track-Test");
    CHECK_FALSE(unconfigured.isConfigured());
    CHECK_FALSE(unconfigured.registerTracking("RR123456789BY"));
    CHECK(unconfigured.lastError().find("TRACK17_API_KEY") != std::string::npos);

    TrackingService service("  secret-key \n", local.url, 1, "Anchor-Track-Test");
    REQUIRE(service.isConfigured());
    CHECK_FALSE(service.registerTracking("   "));
    TrackingInfo info;
    CHECK_FALSE(service.getTrackingInfo("", info));

    REQUIRE(service.registerTracking("RR123456789BY"));
    CHECK(service.lastError().empty());
    REQUIRE(service.getTrackingInfo("RR123456789BY", info));
    CHECK(info.carrier == "Belpost");
    CHECK(info.status == "InTransit");
    CHECK_FALSE(info.delivered);
    CHECK(info.weight_kg == 3);
    CHECK(info.last_event.find("2026-12-08 09:15") != std::string::npos);
    CHECK(info.last_event.find("Минск, BY") != std::string::npos);

    mode = 2;
    CHECK(service.registerTracking("RR123456789BY"));
    REQUIRE(service.getTrackingInfo("RR123456789BY", info));
    CHECK(info.delivered);
    CHECK(info.weight_kg == 2);
    CHECK(info.carrier == "Перевозчик #2051");
    CHECK(info.last_event.find("Вручено адресату") != std::string::npos);

    mode = 3;
    CHECK_FALSE(service.registerTracking("BAD00001"));
    CHECK(service.lastError().find("Carrier") != std::string::npos);
    CHECK_FALSE(service.getTrackingInfo("RR123456789BY", info));
    CHECK(service.lastError().find("register") != std::string::npos);

    mode = 1;
    CHECK_FALSE(service.registerTracking("RR123456789BY"));
    CHECK(service.lastError().find("502") != std::string::npos);
    CHECK_FALSE(service.getTrackingInfo("RR123456789BY", info));
    CHECK(service.lastError().find("500") != std::string::npos);

    local.stop();
    CHECK_FALSE(service.registerTracking("RR123456789BY"));
    CHECK(service.lastError().find("подключиться") != std::string::npos);
}

TEST_CASE("Парсер 17TRACK корректно обрабатывает пограничные JSON-ответы и статусы", "[tracking]") {
    std::string err;
    CHECK_FALSE(TrackingService::parseRegisterResponse("not-json", err));
    CHECK_FALSE(TrackingService::parseRegisterResponse(R"({"code": -18010011, "msg": "Unauthorized"})", err));
    CHECK(err.find("Unauthorized") != std::string::npos);
    CHECK_FALSE(TrackingService::parseRegisterResponse(R"({"code": 42})", err));
    CHECK_FALSE(TrackingService::parseRegisterResponse(R"({"code": 0})", err));
    CHECK_FALSE(TrackingService::parseRegisterResponse(R"({"code": 0, "data": {"accepted": [], "rejected": []}})", err));

    TrackingInfo info;
    CHECK_FALSE(TrackingService::parseTrackInfoResponse("[]", info, err));
    CHECK_FALSE(TrackingService::parseTrackInfoResponse(R"({"code": 5, "msg": "Quota"})", info, err));
    CHECK_FALSE(TrackingService::parseTrackInfoResponse(R"({"code": 5})", info, err));
    CHECK_FALSE(TrackingService::parseTrackInfoResponse(R"({"code": 0})", info, err));
    CHECK_FALSE(TrackingService::parseTrackInfoResponse(R"({"code": 0, "data": {}})", info, err));
    CHECK_FALSE(TrackingService::parseTrackInfoResponse(R"({"code": 0, "data": {"accepted": [123]}})", info, err));
    CHECK(TrackingService::parseTrackInfoResponse(
        R"({"code": 0, "data": {"accepted": [{"number": "RR1", "track_info": {"misc_info": {"weight": "oops"}, "latest_event": {"location": "BY", "time_iso": "2026"}}}]}})",
        info, err));
    CHECK(info.status == "NotFound");
    CHECK(info.weight_kg == 0);

    CHECK(TrackingService::statusLabel("Delivered") == "Доставлен");
    CHECK(TrackingService::statusLabel("InTransit") == "В пути");
    CHECK(TrackingService::statusLabel("InfoReceived") == "Информация получена");
    CHECK(TrackingService::statusLabel("OutForDelivery") == "Выдан курьеру");
    CHECK(TrackingService::statusLabel("AvailableForPickup") == "Ожидает в пункте выдачи");
    CHECK(TrackingService::statusLabel("DeliveryFailure") == "Неудачная попытка доставки");
    CHECK(TrackingService::statusLabel("Exception") == "Проблема с доставкой");
    CHECK(TrackingService::statusLabel("Expired") == "Срок отслеживания истёк");
    CHECK(TrackingService::statusLabel("NotFound") == "Ожидает данных");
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
