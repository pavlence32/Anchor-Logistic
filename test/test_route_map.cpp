#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <stdexcept>
#include "RouteMap.h"

using Catch::Approx;

TEST_CASE("Мини-карта подбирает масштаб и показывает оба конца маршрута", "[map]") {
    const std::vector<Coordinates> points{{27.5615, 53.9045}, {23.6878, 52.0976},
                                           {21.0122, 52.2297}, {13.4050, 52.5200}};
    const auto layout = makeRouteMap(points, 720, 300, 0);
    REQUIRE(layout.path.size() == points.size());
    CHECK(layout.zoom >= 0);
    CHECK(layout.zoom <= 16);
    for (const auto& point : layout.path) {
        CHECK(point.x >= 37.9);
        CHECK(point.x <= 682.1);
        CHECK(point.y >= 37.9);
        CHECK(point.y <= 262.1);
    }
    CHECK(layout.vehicle.x == Approx(layout.path.front().x));
    CHECK(layout.vehicle.y == Approx(layout.path.front().y));
    CHECK_FALSE(layout.tiles.empty());
    for (const auto& tile : layout.tiles) {
        CHECK(tile.x >= 0);
        CHECK(tile.x < (1 << layout.zoom));
        CHECK(tile.y >= 0);
        CHECK(tile.y < (1 << layout.zoom));
        CHECK(tile.screen.x < 720);
        CHECK(tile.screen.x + 256 >= 0);
        CHECK(tile.screen.y < 300);
        CHECK(tile.screen.y + 256 >= 0);
    }
    const auto delivered = makeRouteMap(points, 720, 300, 1);
    CHECK(delivered.vehicle.x == Approx(delivered.path.back().x));
    CHECK(delivered.vehicle.y == Approx(delivered.path.back().y));
}

TEST_CASE("Транспорт движется по длине дороги а не по индексам точек", "[map]") {
    const std::vector<Coordinates> points{{0, 0}, {1, 0}, {4, 0}};
    const auto middle = makeRouteMap(points, 720, 300, 0.5);
    REQUIRE(middle.path.size() == 3);
    CHECK(middle.vehicle_segment == 2);
    CHECK(middle.vehicle.x == Approx((middle.path.front().x + middle.path.back().x) / 2));
    CHECK(middle.vehicle.y == Approx(middle.path.front().y));
    const auto before = makeRouteMap(points, 720, 300, -1);
    const auto after = makeRouteMap(points, 720, 300, 2);
    CHECK(before.vehicle.x == Approx(before.path.front().x));
    CHECK(after.vehicle.x == Approx(after.path.back().x));
    // Положение не зависит от сеанса: одинаковый прогресс даёт ту же точку после перезапуска.
    CHECK(makeRouteMap(points, 720, 300, 0.5).vehicle.x == Approx(middle.vehicle.x));
}

TEST_CASE("Транспорт поворачивает вместе с линией маршрута", "[map]") {
    const std::vector<Coordinates> points{{0, 0}, {1, 0}, {1, 1}};
    const auto turn = makeRouteMap(points, 500, 300, 0.75);
    CHECK(turn.vehicle_segment == 2);
    CHECK(turn.vehicle.x == Approx(turn.path[1].x));
    CHECK(turn.vehicle.y < turn.path[1].y);
    CHECK(turn.vehicle.y > turn.path[2].y);
}

TEST_CASE("Карта работает около линии перемены дат и полюсов", "[map]") {
    const auto dateline = makeRouteMap({{179, 10}, {-179, 11}}, 600, 300, 0.5);
    REQUIRE(dateline.path.size() == 2);
    CHECK(dateline.zoom >= 5);
    CHECK(dateline.path[1].x > dateline.path[0].x);
    for (const auto& tile : dateline.tiles) {
        CHECK(tile.x >= 0);
        CHECK(tile.x < (1 << tile.zoom));
    }
    const auto poles = makeRouteMap({{10, 89}, {11, 90}}, 600, 300, 0.5);
    CHECK(std::isfinite(poles.vehicle.x));
    CHECK(std::isfinite(poles.vehicle.y));
    const auto south = makeRouteMap({{10, -89}, {11, -90}}, 600, 300, 0.5);
    CHECK(std::isfinite(south.vehicle.y));
}

TEST_CASE("Пустой старый маршрут не подменяется выдуманной геометрией", "[map]") {
    CHECK(makeRouteMap({}, 600, 300, 0).path.empty());
    CHECK(makeRouteMap({{27, 53}}, 600, 300, 0).path.empty());
    const auto same = makeRouteMap({{27, 53}, {27, 53}, {27, 53}}, 600, 300, 1);
    CHECK(same.zoom == 16);
    CHECK(same.vehicle.x == Approx(same.path.front().x));
    CHECK(same.vehicle.y == Approx(same.path.front().y));
}

TEST_CASE("Мини-карта отклоняет невалидные размеры и координаты", "[map]") {
    const std::vector<Coordinates> valid{{0, 0}, {1, 1}};
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(makeRouteMap(valid, 0, 300, 0), std::invalid_argument);
    CHECK_THROWS_AS(makeRouteMap(valid, 5000, 300, 0), std::invalid_argument);
    CHECK_THROWS_AS(makeRouteMap(valid, 600, 20, 0), std::invalid_argument);
    CHECK_THROWS_AS(makeRouteMap(valid, nan, 300, 0), std::invalid_argument);
    CHECK_THROWS_AS(makeRouteMap(valid, 600, 300, nan), std::invalid_argument);
    CHECK_THROWS_AS(makeRouteMap({{181, 0}, {1, 1}}, 600, 300, 0), std::invalid_argument);
    CHECK_THROWS_AS(makeRouteMap({{0, 91}, {1, 1}}, 600, 300, 0), std::invalid_argument);
    CHECK_THROWS_AS(makeRouteMap({{nan, 0}, {1, 1}}, 600, 300, 0), std::invalid_argument);
}
