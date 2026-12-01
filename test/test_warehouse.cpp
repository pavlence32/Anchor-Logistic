#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "database.h"
#include "test_fakes.h"

using namespace std::chrono_literals;
using test_support::Fixture;

namespace {
WarehouseItem arrived(int client_id, std::string track, int weight) {
    const auto now = std::time(nullptr);
    return {0, client_id, std::move(track), weight, now - 400, now - 40, 0};
}
}

TEST_CASE_METHOD(Fixture, "Трек получает вес 1–10 кг и ускорение только до склада", "[warehouse]") {
    const auto item = service.registerWarehouseItem(client_id, " al123456789by ");
    CHECK(item.id > 0);
    CHECK(item.tracking_number == "AL123456789BY");
    CHECK(item.weight_kg >= 1);
    CHECK(item.weight_kg <= 10);
    CHECK(item.arrives_at - item.registered_at == 360);
    CHECK_FALSE(item.available(item.registered_at));
    CHECK(item.available(item.arrives_at));
    CHECK(repository.getWarehouseItems(client_id).size() == 1);
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "AL123456789BY"), std::invalid_argument);
    REQUIRE_THROWS_AS(service.registerWarehouseItem(999, "X"), std::invalid_argument);
    for (const std::string& track : std::vector<std::string>{"", "  ", "трек", "AA!", std::string(65, 'A')}) {
        REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, track), std::invalid_argument);
    }
}

TEST_CASE_METHOD(Fixture, "Посылка собирается из прибывших товаров и возвращается при отмене", "[warehouse]") {
    addCourier("Иван", Transport::Car);
    const int a = repository.addWarehouseItem(arrived(client_id, "A", 5));
    const int b = repository.addWarehouseItem(arrived(client_id, "B", 6));
    const int id = service.createShipment(client_id, {a, b});
    const auto order = repository.order(id);
    CHECK(order.Get_weight_kg() == 11);
    CHECK(order.Get_client_id() == client_id);
    CHECK(order.Get_transport() == Transport::Car);
    CHECK_FALSE(repository.getWarehouseItems(client_id)[0].available());
    REQUIRE_THROWS_AS(service.createShipment(client_id, {a}), std::invalid_argument);
    service.cancelOrder(id);
    CHECK(repository.getWarehouseItems(client_id)[0].available());
    CHECK(service.createShipment(client_id, {a}) > 0);
}

TEST_CASE_METHOD(Fixture, "Новые треки соответствуют формату AL и девять цифр и BY", "[warehouse][tracking]") {
    const std::string number = GENERATE(
        "AL000000000BY", "al999999999by", "\t AL012345678BY \r\n");
    const auto item = service.registerWarehouseItem(client_id, number);
    CHECK(item.tracking_number.size() == 13);
    CHECK(item.tracking_number.substr(0, 2) == "AL");
    CHECK(item.tracking_number.substr(11) == "BY");
    CHECK(repository.getWarehouseItems(client_id).size() == 1);
}

TEST_CASE_METHOD(Fixture, "Ошибочный формат трека не добавляет товар", "[warehouse][tracking]") {
    const std::string number = GENERATE(
        "", "AL12345678BY", "AL1234567890BY", "AB123456789BY", "AL123456789CN",
        "AL12345A789BY", "AL12345678-BY", "AL123 456789BY", "АЛ123456789BY",
        "AL１２３４５６７８９BY", "AL123456789BY!");
    CHECK_THROWS_AS(service.registerWarehouseItem(client_id, number), std::invalid_argument);
    CHECK(repository.getWarehouseItems(client_id).empty());
}

TEST_CASE_METHOD(Fixture, "Нельзя отправить отсутствующие чужие и ещё не прибывшие товары", "[warehouse]") {
    addCourier("Иван", Transport::Car);
    const int own = repository.addWarehouseItem(arrived(client_id, "A", 3));
    const int foreign = repository.addWarehouseItem(arrived(client_id + 1, "B", 3));
    const auto pending = service.registerWarehouseItem(client_id, "AL000000001BY");
    REQUIRE_THROWS_AS(service.createShipment(client_id, {}), std::invalid_argument);
    REQUIRE_THROWS_AS(service.createShipment(client_id, {own, own}), std::invalid_argument);
    REQUIRE_THROWS_AS(service.createShipment(client_id, {own, foreign}), std::invalid_argument);
    REQUIRE_THROWS_AS(service.createShipment(client_id, {pending.id}), std::invalid_argument);
    REQUIRE_THROWS_AS(service.createShipment(client_id, {999}), std::invalid_argument);
    REQUIRE_THROWS_AS(service.createShipment(999, {own}), std::invalid_argument);
    CHECK(repository.orderCount() == 0);
    CHECK(repository.getCouriers()[0].Is_available());
    CHECK(repository.getWarehouseItems(client_id)[0].available());
}

TEST_CASE_METHOD(Fixture, "Суммарный вес определяет транспорт без ручного ввода", "[warehouse]") {
    addCourier("Грузовик", Transport::Truck);
    std::vector<int> ids;
    for (int i = 0; i < 3; ++i)
        ids.push_back(repository.addWarehouseItem(arrived(client_id, std::to_string(i), 10)));
    const int id = service.createShipment(client_id, ids);
    CHECK(repository.order(id).Get_weight_kg() == 30);
    CHECK(repository.order(id).Get_transport() == Transport::Truck);
}

TEST_CASE_METHOD(Fixture, "Ошибка маршрута не списывает товар со склада", "[warehouse]") {
    const int courier = addCourier("Иван", Transport::Car);
    const int item = repository.addWarehouseItem(arrived(client_id, "A", 5));
    router.succeeds = false;
    REQUIRE_THROWS_AS(service.createShipment(client_id, {item}), std::runtime_error);
    CHECK(repository.getWarehouseItems(client_id)[0].available());
    CHECK(repository.orderCount() == 0);
    CHECK(repository.courier(courier).Is_available());
}

TEST_CASE("Вес свыше 10 кг добавляет реальные часы без ускорения", "[warehouse][simulation]") {
    test_support::FakeRepository repo;
    SimulationEngine simulation(repo, 1s, 1.0);
    const int weight = GENERATE(1, 10, 11, 12, 20, 30);
    const Order order(1, 1, 1, weight, Transport::Car, OrderStatus::Assigned,
        std::time(nullptr), RouteResult(1000, 600));
    CHECK(simulation.deliveryDelay(order) == 600s + std::chrono::hours(weight > 10 ? weight : 0));
    CHECK(LogisticService::weightDelay(weight).count() == (weight > 10 ? weight : 0));
}

TEST_CASE("Склад SQLite защищает принадлежность вес и повторную отправку", "[warehouse][database]") {
    Database db(":memory:");
    const int client = db.AddClient(Client(0, "Иван", "+375", "Минск", Coordinates()));
    const int other = db.AddClient(Client(0, "Анна", "+376", "Минск", Coordinates()));
    const int a = db.AddWarehouseItem(arrived(client, "A", 5));
    const int b = db.AddWarehouseItem(arrived(client, "B", 6));
    const int foreign = db.AddWarehouseItem(arrived(other, "C", 2));
    auto pending = arrived(client, "PENDING", 1);
    pending.arrives_at = std::time(nullptr) + 360;
    const int pending_id = db.AddWarehouseItem(pending);
    REQUIRE_THROWS_AS(db.AddWarehouseItem(arrived(other, "A", 1)), std::invalid_argument);
    REQUIRE_THROWS_AS(db.AddWarehouseItem(arrived(client, "INVALID", 11)), std::runtime_error);
    Order order(0, client, 0, 11, Transport::Car, OrderStatus::Assigned,
                std::time(nullptr), RouteResult(1000, 600), "Минск");
    REQUIRE_THROWS_AS(db.AddShipment(order, {}), std::invalid_argument);
    REQUIRE_THROWS_AS(db.AddShipment(order, {a, a}), std::invalid_argument);
    REQUIRE_THROWS_AS(db.AddShipment(order, {a, foreign}), std::invalid_argument);
    REQUIRE_THROWS_AS(db.AddShipment(order, {a, pending_id}), std::invalid_argument);
    REQUIRE_THROWS_AS(db.AddShipment(order, {a, 999}), std::invalid_argument);
    REQUIRE_THROWS_AS(db.AddShipment(order, {a}), std::invalid_argument);
    CHECK(db.GetAllOrders().empty());
    CHECK(db.GetWarehouseItems(client)[0].available());
    const int id = db.AddShipment(order, {a, b});
    REQUIRE(id > 0);
    REQUIRE(db.GetOrder(id).has_value());
    CHECK(db.GetOrder(id)->Get_weight_kg() == 11);
    CHECK(db.GetRoute(id)->duration_s == 600);
    CHECK(db.GetWarehouseItems(client)[0].order_id == id);
    CHECK(db.GetWarehouseItems(other).size() == 1);
    REQUIRE_THROWS_AS(db.AddShipment(order, {a, b}), std::invalid_argument);
    CHECK(db.ReleaseWarehouseItems(id));
    CHECK_FALSE(db.GetWarehouseItems(client)[0].available());
    REQUIRE(db.UpdateOrderStatus(id, OrderStatus::Cancelled));
    CHECK(db.ReleaseWarehouseItems(id));
    CHECK(db.GetWarehouseItems(client)[0].available());
    CHECK(db.AddShipment(order, {a, b}) > 0);
}
