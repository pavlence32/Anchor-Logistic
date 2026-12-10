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

TEST_CASE_METHOD(Fixture, "Трек получает вес 2–50 кг и ускорение только до склада", "[warehouse]") {
    const auto item = service.registerWarehouseItem(client_id, " al123456789by ");
    CHECK(item.id > 0);
    CHECK(item.tracking_number == "AL123456789BY");
    CHECK(item.weight_kg >= 2);
    CHECK(item.weight_kg <= 50);
    CHECK(item.arrives_at - item.registered_at == 360);
    CHECK_FALSE(item.available(item.registered_at));
    CHECK(item.available(item.arrives_at));
    CHECK(repository.getWarehouseItems(client_id).size() == 1);
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "al123456789by"), std::invalid_argument);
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
    REQUIRE_THROWS_AS(db.AddWarehouseItem(arrived(client, "INVALID", 51)), std::runtime_error);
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

TEST_CASE_METHOD(Fixture, "Реальные треки интегрируются через провайдер без расхода квоты на AL...BY", "[warehouse][tracking]") {
    test_support::StubTrackingProvider tracker;
    service.setTrackingProvider(&tracker);
    REQUIRE(service.hasRealTracking());

    // Учебный формат AL...BY работает локально и не тратит квоту 17TRACK.
    const auto sim = service.registerWarehouseItem(client_id, "al123456789by");
    CHECK_FALSE(sim.is_real_tracking);
    CHECK(tracker.register_calls == 0);
    CHECK(tracker.info_calls == 0);

    // Опечатки в учебном формате AL...BY отклоняются до обращения к внешнему API.
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "AL12345678BY"), std::invalid_argument);
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "SHORT1"), std::invalid_argument);
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "ONLYLETTERSABCDEF"), std::invalid_argument);
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "RR12345-6789BY"), std::invalid_argument);
    CHECK(tracker.register_calls == 0);

    // Регистрация реального трек-номера (в пути).
    tracker.info = {"Belpost", "InTransit", "Минск — В пути", false, 7};
    const auto real_item = service.registerWarehouseItem(client_id, " rr123456789by ");
    CHECK(real_item.is_real_tracking);
    CHECK(real_item.tracking_number == "RR123456789BY");
    CHECK(real_item.carrier == "Belpost");
    CHECK(real_item.tracking_status == "InTransit");
    CHECK(real_item.weight_kg == 7);
    CHECK_FALSE(real_item.available());
    CHECK(tracker.register_calls == 1);
    CHECK(tracker.info_calls == 1);

    // Повторное добавление того же трека отклоняется до вызова API (квота защищена).
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "RR123456789BY"), std::invalid_argument);
    CHECK(tracker.register_calls == 1);

    // Обновление статуса: посылка ещё в пути -> затем доставлена на склад.
    tracker.info = {"Belpost", "OutForDelivery", "Минск — Выдано курьеру", false, 8};
    const auto mid = service.refreshWarehouseItem(client_id, real_item.id);
    CHECK(mid.tracking_status == "OutForDelivery");
    CHECK(mid.weight_kg == 8);
    CHECK_FALSE(mid.available());

    tracker.info = {"Belpost", "Delivered", "Минск — Доставлено на склад", true, 8};
    CHECK(service.refreshAllWarehouseItems(client_id) == 1);
    const auto items = repository.getWarehouseItems(client_id);
    REQUIRE(items.size() == 2);
    CHECK(items[1].available());
    CHECK(items[1].tracking_status == "Delivered");

    // Ручное подтверждение прибытия для другого реального трека, когда перевозчик задерживает статус.
    tracker.info_succeeds = false;
    const auto pending_real = service.registerWarehouseItem(client_id, "LP00123456789012");
    CHECK_FALSE(pending_real.available());
    CHECK(pending_real.tracking_status == "NotFound");

    const auto confirmed = service.confirmWarehouseItemArrival(client_id, pending_real.id);
    CHECK(confirmed.available());
    CHECK(confirmed.tracking_status == "Delivered");

    // Сборка отправки из доставленных реальных треков.
    addCourier("Иван", Transport::Car);
    const int order_id = service.createShipment(client_id, {real_item.id});
    CHECK(order_id > 0);
    REQUIRE_THROWS_AS(service.confirmWarehouseItemArrival(client_id, real_item.id), std::logic_error);

    // Ошибки валидации и провайдера.
    REQUIRE_THROWS_AS(service.refreshWarehouseItem(client_id, sim.id), std::invalid_argument);
    REQUIRE_THROWS_AS(service.confirmWarehouseItemArrival(client_id, sim.id), std::invalid_argument);
    REQUIRE_THROWS_AS(service.refreshWarehouseItem(client_id, 9999), std::invalid_argument);
    REQUIRE_THROWS_AS(service.confirmWarehouseItemArrival(client_id, 9999), std::invalid_argument);
    REQUIRE_THROWS_AS(service.refreshWarehouseItem(9999, real_item.id), std::invalid_argument);
    REQUIRE_THROWS_AS(service.refreshAllWarehouseItems(9999), std::invalid_argument);
    REQUIRE_THROWS_AS(service.confirmWarehouseItemArrival(9999, pending_real.id), std::invalid_argument);
    REQUIRE_THROWS_AS(service.refreshWarehouseItem(client_id, pending_real.id), std::runtime_error);

    tracker.register_succeeds = false;
    REQUIRE_THROWS_AS(service.registerWarehouseItem(client_id, "EE987654321CN"), std::runtime_error);

    tracker.configured = false;
    CHECK_FALSE(service.hasRealTracking());
    REQUIRE_THROWS_AS(service.refreshWarehouseItem(client_id, pending_real.id), std::runtime_error);
    REQUIRE_THROWS_AS(service.refreshAllWarehouseItems(client_id), std::runtime_error);
}

TEST_CASE("SQLite сохраняет и обновляет поля реального трекинга", "[warehouse][database][tracking]") {
    Database db(":memory:");
    const int client = db.AddClient(Client(0, "Павел", "+375291112233", "Минск", Coordinates()));
    WarehouseItem item;
    item.client_id = client;
    item.tracking_number = "RR999888777BY";
    item.weight_kg = 4;
    item.registered_at = 1000;
    item.arrives_at = WarehouseItem::pending_arrival_time;
    item.is_real_tracking = true;
    item.carrier = "Belpost";
    item.tracking_status = "InTransit";
    item.last_event = "Минск — Сортировка";
    item.last_synced_at = 1005;

    CHECK_FALSE(db.HasWarehouseTrackingNumber("RR999888777BY"));
    const int id = db.AddWarehouseItem(item);
    REQUIRE(id > 0);
    CHECK(db.HasWarehouseTrackingNumber("RR999888777BY"));

    auto loaded = db.GetWarehouseItems(client);
    REQUIRE(loaded.size() == 1);
    CHECK(loaded[0].is_real_tracking);
    CHECK(loaded[0].carrier == "Belpost");
    CHECK(loaded[0].tracking_status == "InTransit");
    CHECK(loaded[0].last_event == "Минск — Сортировка");
    CHECK(loaded[0].last_synced_at == 1005);
    CHECK_FALSE(loaded[0].available(2000));

    loaded[0].tracking_status = "Delivered";
    loaded[0].last_event = "Доставлено на склад";
    loaded[0].arrives_at = 2000;
    loaded[0].weight_kg = 6;
    loaded[0].last_synced_at = 2000;
    REQUIRE(db.UpdateWarehouseItemTracking(loaded[0]));

    auto updated = db.GetWarehouseItems(client);
    REQUIRE(updated.size() == 1);
    CHECK(updated[0].tracking_status == "Delivered");
    CHECK(updated[0].weight_kg == 6);
    CHECK(updated[0].available(2000));

    loaded[0].client_id = client + 999;
    CHECK_FALSE(db.UpdateWarehouseItemTracking(loaded[0]));
}
