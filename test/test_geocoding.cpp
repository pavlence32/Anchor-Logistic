// Тесты разбора ответов Nominatim и OSRM, а также кодирования URL.

#include <catch2/catch_test_macros.hpp>

#include <string>

#include "GeocodingService.h"
#include "RoutingService.h"
#include "AddressSuggestions.h"

TEST_CASE("Адрес кодируется для query-параметра", "[geocoding]") {
    CHECK(GeocodingService::urlEncode("Minsk") == "Minsk");
    CHECK(GeocodingService::urlEncode("Minsk, Lenina 1") ==
          "Minsk%2C%20Lenina%201");
    CHECK(GeocodingService::urlEncode("a-b_c.d~e") == "a-b_c.d~e");
    // Кириллица в UTF-8 кодируется побайтно.
    CHECK(GeocodingService::urlEncode("Минск") ==
          "%D0%9C%D0%B8%D0%BD%D1%81%D0%BA");
}

TEST_CASE("Ответ Nominatim переводится в координаты", "[geocoding]") {
    const std::string body = R"([
        {
            "place_id": 123,
            "lat": "53.9024716",
            "lon": "27.5618225",
            "display_name": "Минск, Беларусь"
        }
    ])";

    Coordinates coordinates;
    REQUIRE(GeocodingService::parseResponse(body, coordinates));
    // Nominatim отдаёт lat, lon, а Coordinates хранит longitude, latitude.
    CHECK(coordinates.longitude == 27.5618225);
    CHECK(coordinates.latitude == 53.9024716);
}

TEST_CASE("Некорректный ответ Nominatim отклоняется", "[geocoding]") {
    Coordinates coordinates;

    CHECK_FALSE(GeocodingService::parseResponse("[]", coordinates));
    CHECK_FALSE(GeocodingService::parseResponse("{}", coordinates));
    CHECK_FALSE(GeocodingService::parseResponse("не json", coordinates));
    CHECK_FALSE(GeocodingService::parseResponse(
        R"([{"lat": "53.9"}])", coordinates));
}

TEST_CASE("Ответ OSRM переводится в расстояние и время", "[routing]") {
    const std::string body = R"({
        "code": "Ok",
        "routes": [
            {"distance": 12345.6, "duration": 987.6}
        ],
        "waypoints": []
    })";

    RouteResult route;
    REQUIRE(RoutingService::parseResponse(body, route));
    CHECK(route.distance_m == 12345.6);
    CHECK(route.duration_s == 987.6);
}

TEST_CASE("Ответ OSRM без маршрута отклоняется", "[routing]") {
    RouteResult route;

    CHECK_FALSE(RoutingService::parseResponse(
        R"({"code": "NoRoute", "routes": []})", route));
    CHECK_FALSE(RoutingService::parseResponse(
        R"({"code": "Ok", "routes": []})", route));
    CHECK_FALSE(RoutingService::parseResponse(
        R"({"code": "Ok"})", route));
    CHECK_FALSE(RoutingService::parseResponse("не json", route));
}

TEST_CASE("Подсказки адресов сопоставляются регулярными выражениями", "[addresses]") {
    CHECK(AddressSuggestions::matches("мин ЛЕН", "Минск, улица Ленина, 12"));
    CHECK(AddressSuggestions::matches("Лени минск", "Минск, улица Ленина"));
    CHECK(AddressSuggestions::matches("ОРЕЛ", "Орёл"));
    CHECK(AddressSuggestions::matches("МІН", "Мінск"));
    CHECK(AddressSuggestions::matches("Минск, 12", "Минск, улица Ленина, 12"));
    CHECK_FALSE(AddressSuggestions::matches("Гомель", "Минск, улица Ленина"));
    CHECK_FALSE(AddressSuggestions::matches("   ", "Минск"));
    // Пользовательский ввод — текст, а не исполняемый шаблон regex.
    CHECK_FALSE(AddressSuggestions::matches(".*", "Минск"));
    CHECK(AddressSuggestions::matches("12(а)", "Минск, Ленина, 12(а)"));
    CHECK_FALSE(AddressSuggestions::matches("[", "Минск"));
}

TEST_CASE("Ответ Photon содержит адрес и координаты выбранной подсказки", "[addresses]") {
    const auto result = AddressSuggestions::parseResponse(R"({"features":[
        {"properties":{"city":"Минск","street":"Ленина","housenumber":"12"},
         "geometry":{"coordinates":[27.56,53.90]}},
        {"properties":{"city":"Минск","street":"Ленина","housenumber":"12"},
         "geometry":{"coordinates":[27.56,53.90]}},
        {"properties":{"city":"Некорректный"},"geometry":{"coordinates":[200,100]}},
        {"properties":null},
        {"properties":{"city":123},"geometry":{"coordinates":[27,53]}}
    ]})");
    REQUIRE(result.error.empty());
    REQUIRE(result.addresses.size() == 1);
    CHECK(result.addresses[0].label == "Минск, Ленина, 12");
    CHECK(result.addresses[0].coordinates.longitude == 27.56);
    CHECK(result.addresses[0].coordinates.latitude == 53.90);
    CHECK_FALSE(AddressSuggestions::parseResponse("not JSON").error.empty());
    CHECK_FALSE(AddressSuggestions::parseResponse(R"({"features":null})").error.empty());
    CHECK(AddressSuggestions::parseResponse(R"({"features":[]})").addresses.empty());
}

TEST_CASE("Города контрольных точек следуют геометрии автомобильного маршрута", "[routing][journal]") {
    RouteResult route;
    REQUIRE(RoutingService::parseResponse(R"({"code":"Ok","routes":[{
        "distance":1000000,"duration":36000,
        "geometry":{"type":"LineString","coordinates":[
            [27.5615,53.9045],[23.6878,52.0976],[21.0122,52.2297],[13.4050,52.5200]
        ]}
    }]})", route));
    REQUIRE(route.checkpoints.size() == 2);
    REQUIRE(route.geometry.size() == 4);
    CHECK(route.geometry.front().longitude == 27.5615);
    CHECK(route.geometry.back().longitude == 13.4050);
    CHECK(route.checkpoints[0].name == "Brest");
    CHECK(route.checkpoints[1].name == "Warsaw");
    CHECK(route.checkpoints[0].fraction > 0);
    CHECK(route.checkpoints[0].fraction < route.checkpoints[1].fraction);
    CHECK(route.checkpoints[1].fraction < 1);
}

TEST_CASE("Для маршрутов без известных городов используются нейтральные точки", "[routing][journal]") {
    RouteResult route;
    REQUIRE(RoutingService::parseResponse(R"({"code":"Ok","routes":[{
        "distance":1000,"duration":120,"geometry":{"coordinates":[null,[1],["bad",2],[200,100],[0,0],[0,0]]}
    }]})", route));
    REQUIRE(route.checkpoints.size() == 3);
    CHECK(route.checkpoints[0].fraction == 0.25);
    CHECK(route.checkpoints[2].fraction == 0.75);
}
