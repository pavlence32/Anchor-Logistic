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
    CHECK(result.addresses[0].label == "Минск, Ленина 12");
    CHECK(result.addresses[0].coordinates.longitude == 27.56);
    CHECK(result.addresses[0].coordinates.latitude == 53.90);
    CHECK_FALSE(AddressSuggestions::parseResponse("not JSON").error.empty());
    CHECK_FALSE(AddressSuggestions::parseResponse(R"({"features":null})").error.empty());
    CHECK(AddressSuggestions::parseResponse(R"({"features":[]})").addresses.empty());
}

TEST_CASE("Подсказки показывают город улицу и дом без микрорайонов и организаций", "[addresses]") {
    const auto result = AddressSuggestions::parseResponse(R"({"features":[
        {"properties":{"city":"Мінск","district":"Сельгаспасёлак","street":"вуліца Сурганава",
          "housenumber":"12А","name":"Минсктранс","state":"Мінск","country":"Беларусь","postcode":"220013"},
         "geometry":{"coordinates":[27.59,53.92]}},
        {"properties":{"city":"  Минск  ","street":" улица   Ленина ","housenumber":" 5 корпус 2 ","country":" Беларусь "},
         "geometry":{"coordinates":[27.56,53.90]}},
        {"properties":{"city":"Łódź","street":"ulica Świętego Józefa","housenumber":"7/9",
          "name":"Parafia","state":"Łódzkie","country":"Polska"},
         "geometry":{"coordinates":[19.45,51.76]}}
    ]})");
    REQUIRE(result.error.empty());
    REQUIRE(result.addresses.size() == 3);
    CHECK(result.addresses[0].label == "Мінск, вуліца Сурганава 12А, Беларусь");
    CHECK(result.addresses[0].detail == "Минсктранс");
    CHECK(result.addresses[0].coordinates.longitude == 27.59);
    CHECK(result.addresses[0].coordinates.latitude == 53.92);
    CHECK(result.addresses[1].label == "Минск, улица Ленина 5 корпус 2, Беларусь");
    CHECK(result.addresses[1].detail.empty());
    CHECK(result.addresses[2].label == "Łódź, ulica Świętego Józefa 7/9, Polska");
    CHECK(result.addresses[2].detail == "Parafia · Łódzkie");
    CHECK(result.addresses[2].label.find('?') == std::string::npos);
}

TEST_CASE("Подсказки без полного адреса сохраняют название места и доступные части", "[addresses]") {
    const auto result = AddressSuggestions::parseResponse(R"({"features":[
        {"properties":{"name":"Мінск","state":"МІНСК","country":"Беларусь"},
         "geometry":{"coordinates":[27.56,53.90]}},
        {"properties":{"city":"Мінск","name":"праспект Незалежнасці","osm_key":"highway","country":"Беларусь"},
         "geometry":{"coordinates":[27.57,53.91]}},
        {"properties":{"city":"Vilnius","name":"Geležinkelio stotis","country":"Lietuva"},
         "geometry":{"coordinates":[25.28,54.67]}},
        {"properties":{"locality":"Вёска","street":"Цэнтральная","housenumber":"2","country":"Беларусь"},
         "geometry":{"coordinates":[27,53]}},
        {"properties":{"street":"Лесная","housenumber":"3","state":"Минская область","country":"Беларусь"},
         "geometry":{"coordinates":[27.1,53.1]}},
        {"properties":{"district":"Сельский район","state":"Область","country":"Страна"},
         "geometry":{"coordinates":[27.2,53.2]}},
        {"properties":{"name":"12","housenumber":"12","country":"Беларусь"},
         "geometry":{"coordinates":[27.3,53.3]}}
    ]})");
    REQUIRE(result.addresses.size() == 7);
    CHECK(result.addresses[0].label == "Мінск, Беларусь");
    CHECK(result.addresses[1].label == "Мінск, праспект Незалежнасці, Беларусь");
    CHECK(result.addresses[2].label == "Vilnius, Geležinkelio stotis, Lietuva");
    CHECK(result.addresses[3].label == "Вёска, Цэнтральная 2, Беларусь");
    CHECK(result.addresses[4].label == "Лесная 3, Минская область, Беларусь");
    CHECK(result.addresses[5].label == "Сельский район, Область, Страна");
    CHECK(result.addresses[6].label == "12, Беларусь");
}

TEST_CASE("Одинаковые подписи разных мест не подменяют координаты", "[addresses]") {
    const auto result = AddressSuggestions::parseResponse(R"({"features":[
        {"properties":{"city":"Мінск","street":"Сурганава","name":"Магазин"},
         "geometry":{"coordinates":[27.56,53.90]}},
        {"properties":{"city":"Мінск","street":"Сурганава","name":"Аптека"},
         "geometry":{"coordinates":[27.57,53.91]}},
        {"properties":{"city":"Мінск","street":"Сурганава","name":"Дубликат"},
         "geometry":{"coordinates":[27.56,53.90]}}
    ]})");
    REQUIRE(result.addresses.size() == 2);
    CHECK(result.addresses[0].label == "Мінск, Сурганава");
    CHECK(result.addresses[1].label == result.addresses[0].label);
    CHECK(result.addresses[0].coordinates.longitude == 27.56);
    CHECK(result.addresses[1].coordinates.longitude == 27.57);
    CHECK(result.addresses[0].detail == "Магазин");
    CHECK(result.addresses[1].detail == "Аптека");
    // Знак вопроса в запросе — буквальный символ, не шаблон regex.
    CHECK_FALSE(AddressSuggestions::matches("12?", "Минск, улица Ленина 12"));
    CHECK(AddressSuggestions::matches("12?", "Минск, улица Ленина 12?"));
}

TEST_CASE("Выбранный OSM-адрес получает русское название без смены координат", "[addresses][localization]") {
    const auto suggestions = AddressSuggestions::parseResponse(R"({"features":[
        {"properties":{"osm_type":"W","osm_id":330429129,"city":"Мінск",
          "street":"вуліца Сурганава","housenumber":"12","country":"Беларусь"},
         "geometry":{"coordinates":[27.5929784,53.9266049]}}
    ]})");
    REQUIRE(suggestions.addresses.size() == 1);
    const auto& source = suggestions.addresses[0];
    CHECK(source.osm_type == "W");
    CHECK(source.osm_id == 330429129);
    CHECK(source.house_number == "12");
    const auto result = AddressSuggestions::parseRussianResponse(R"([
        {"osm_type":"way","osm_id":330429129,"lat":"0","lon":"0","name":"Минсктранс",
         "address":{"road":"улица Сурганова","city":"Минск","suburb":"Сельхозпосёлок",
                    "house_number":"12","country":"Беларусь"}}
    ])", source);
    REQUIRE(result.error.empty());
    REQUIRE(result.addresses.size() == 1);
    CHECK(result.addresses[0].label == "Минск, улица Сурганова 12, Беларусь");
    CHECK(result.addresses[0].detail == "Минсктранс");
    CHECK(result.addresses[0].coordinates.longitude == source.coordinates.longitude);
    CHECK(result.addresses[0].coordinates.latitude == source.coordinates.latitude);
    CHECK(result.addresses[0].osm_id == source.osm_id);
    // Если номер дома есть в Photon, неполные данные lookup не должны его терять.
    const auto incomplete = AddressSuggestions::parseRussianResponse(R"([
        {"osm_type":"way","osm_id":330429129,
         "address":{"road":"улица Сурганова","city":"Минск","country":"Беларусь"}}
    ])", source);
    REQUIRE(incomplete.addresses.size() == 1);
    CHECK(incomplete.addresses[0].label == "Минск, улица Сурганова 12, Беларусь");
}

TEST_CASE("Русское название используется только для того же объекта OSM", "[addresses][localization]") {
    AddressSuggestion source{"Исходный адрес", Coordinates(27, 53), {}};
    source.osm_type = "N";
    source.osm_id = 42;
    for (const std::string body : {
            "not JSON", "{}", "[]", "[null]",
            R"([{"osm_type":"node","osm_id":43,"address":{"city":"Другой город"}}])",
            R"([{"osm_type":"way","osm_id":42,"address":{"city":"Другой объект"}}])",
            R"([{"osm_type":"node","osm_id":"42","address":{"city":"Город"}}])",
            R"([{"osm_type":"node","osm_id":42,"address":null}])",
            R"([{"osm_type":"node","osm_id":42,"address":{"country":"Беларусь"}}])"}) {
        const auto result = AddressSuggestions::parseRussianResponse(body, source);
        CHECK(result.addresses.empty());
        CHECK_FALSE(result.error.empty());
    }
    const auto rural = AddressSuggestions::parseRussianResponse(R"([
        {"osm_type":"node","osm_id":42,"name":"Деревня",
         "address":{"village":"Деревня","state":"Минская область","country":"Беларусь"}}
    ])", source);
    REQUIRE(rural.addresses.size() == 1);
    CHECK(rural.addresses[0].label == "Деревня, Беларусь");
    CHECK(rural.addresses[0].detail == "Минская область");
    CHECK(source.label == "Исходный адрес");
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
