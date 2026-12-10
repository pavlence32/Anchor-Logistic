#include "database.h"
#include "database_helpers.h"

#include <set>
#include <stdexcept>

int Database::AddWarehouseItem(const WarehouseItem& item) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "INSERT INTO warehouse_items "
        "(client_id, tracking_number, weight_kg, registered_at, arrives_at, "
        "is_real_tracking, carrier, tracking_status, last_event, last_synced_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось подготовить добавление товара");
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_int(stmt, 1, item.client_id);
    sqlite3_bind_text(stmt, 2, item.tracking_number.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, item.weight_kg);
    sqlite3_bind_int64(stmt, 4, item.registered_at);
    sqlite3_bind_int64(stmt, 5, item.arrives_at);
    sqlite3_bind_int(stmt, 6, item.is_real_tracking ? 1 : 0);
    sqlite3_bind_text(stmt, 7, item.carrier.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, item.tracking_status.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 9, item.last_event.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 10, item.last_synced_at);
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        if (sqlite3_extended_errcode(db_) == SQLITE_CONSTRAINT_UNIQUE)
            throw std::invalid_argument("Этот трек-номер уже добавлен");
        throw std::runtime_error("Не удалось сохранить товар");
    }
    return static_cast<int>(sqlite3_last_insert_rowid(db_));
}

std::vector<WarehouseItem> Database::GetWarehouseItems(int client_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT id, client_id, tracking_number, weight_kg, registered_at, "
        "arrives_at, COALESCE(order_id, 0), is_real_tracking, carrier, "
        "tracking_status, last_event, last_synced_at "
        "FROM warehouse_items WHERE client_id = ? ORDER BY id;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось загрузить склад");
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_int(stmt, 1, client_id);
    std::vector<WarehouseItem> items;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        WarehouseItem item;
        item.id = sqlite3_column_int(stmt, 0);
        item.client_id = sqlite3_column_int(stmt, 1);
        item.tracking_number = db_internal::ColumnText(stmt, 2);
        item.weight_kg = sqlite3_column_int(stmt, 3);
        item.registered_at = static_cast<std::time_t>(sqlite3_column_int64(stmt, 4));
        item.arrives_at = static_cast<std::time_t>(sqlite3_column_int64(stmt, 5));
        item.order_id = sqlite3_column_int(stmt, 6);
        item.is_real_tracking = sqlite3_column_int(stmt, 7) != 0;
        item.carrier = db_internal::ColumnText(stmt, 8);
        item.tracking_status = db_internal::ColumnText(stmt, 9);
        item.last_event = db_internal::ColumnText(stmt, 10);
        item.last_synced_at = static_cast<std::time_t>(sqlite3_column_int64(stmt, 11));
        items.push_back(std::move(item));
    }
    return items;
}

bool Database::HasWarehouseTrackingNumber(const std::string& tracking_number) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_,
        "SELECT 1 FROM warehouse_items WHERE tracking_number = ? LIMIT 1;",
        -1, &stmt, nullptr) != SQLITE_OK) return false;
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_text(stmt, 1, tracking_number.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(stmt) == SQLITE_ROW;
}

bool Database::UpdateWarehouseItemTracking(const WarehouseItem& item) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "UPDATE warehouse_items SET weight_kg = ?, arrives_at = ?, "
        "carrier = ?, tracking_status = ?, last_event = ?, last_synced_at = ? "
        "WHERE id = ? AND client_id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return false;
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_int(stmt, 1, item.weight_kg);
    sqlite3_bind_int64(stmt, 2, item.arrives_at);
    sqlite3_bind_text(stmt, 3, item.carrier.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, item.tracking_status.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, item.last_event.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, item.last_synced_at);
    sqlite3_bind_int(stmt, 7, item.id);
    sqlite3_bind_int(stmt, 8, item.client_id);
    return sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) == 1;
}

int Database::AddShipment(const Order& order, const std::vector<int>& item_ids) {
    // Внешний lock защищает также промежуток между вставкой и привязкой товаров.
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (item_ids.empty() || std::set<int>(item_ids.begin(), item_ids.end()).size() != item_ids.size())
        throw std::invalid_argument("Выберите разные товары для отправки");
    if (!BeginTransaction()) throw std::runtime_error("Не удалось начать отправку");
    try {
        // AddOrder управляет своей транзакцией, поэтому здесь вставляем тот же набор полей.
        sqlite3_stmt* insert = nullptr;
        const char* sql = "INSERT INTO orders (client_id, courier_id, weight_kg, transport, status, "
            "created_at, destination_address, delivery_tariff, delivery_price) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, sql, -1, &insert, nullptr) != SQLITE_OK)
            throw std::runtime_error("Не удалось создать посылку");
        db_internal::StatementGuard insert_guard(insert);
        sqlite3_bind_int(insert, 1, order.Get_client_id());
        if (order.Get_courier_id() > 0) sqlite3_bind_int(insert, 2, order.Get_courier_id());
        else sqlite3_bind_null(insert, 2);
        sqlite3_bind_double(insert, 3, order.Get_weight_kg());
        sqlite3_bind_text(insert, 4, db_internal::TransportToDb(order.Get_transport()), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(insert, 5, db_internal::StatusToDb(order.Get_status()), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(insert, 6, order.Get_created_at());
        sqlite3_bind_text(insert, 7, order.Get_destination_address().c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(insert, 8, db_internal::DeliveryTariffToDb(order.Get_delivery_tariff()), -1, SQLITE_TRANSIENT);
        sqlite3_bind_double(insert, 9, order.Get_delivery_price_usd());
        if (sqlite3_step(insert) != SQLITE_DONE) throw std::runtime_error("Не удалось сохранить посылку");
        const int id = static_cast<int>(sqlite3_last_insert_rowid(db_));
        if (!InsertRoute(id, order.Get_route())) throw std::runtime_error("Не удалось сохранить маршрут");
        int total_weight = 0;
        for (int item_id : item_ids) {
            sqlite3_stmt* update = nullptr;
            if (sqlite3_prepare_v2(db_, "UPDATE warehouse_items SET order_id = ? "
                "WHERE id = ? AND client_id = ? AND order_id IS NULL AND arrives_at <= ?;",
                -1, &update, nullptr) != SQLITE_OK)
                throw std::runtime_error("Не удалось подготовить товары");
            db_internal::StatementGuard update_guard(update);
            sqlite3_bind_int(update, 1, id);
            sqlite3_bind_int(update, 2, item_id);
            sqlite3_bind_int(update, 3, order.Get_client_id());
            sqlite3_bind_int64(update, 4, std::time(nullptr));
            if (sqlite3_step(update) != SQLITE_DONE || sqlite3_changes(db_) != 1)
                throw std::invalid_argument("Товар ещё не на складе, уже отправлен или принадлежит другому клиенту");
        }
        for (const auto& item : GetWarehouseItems(order.Get_client_id()))
            if (item.order_id == id) total_weight += item.weight_kg;
        if (total_weight != order.Get_weight_kg()) throw std::invalid_argument("Вес товаров изменился");
        if (!Commit()) throw std::runtime_error("Не удалось завершить отправку");
        return id;
    } catch (...) {
        Rollback();
        throw;
    }
}

bool Database::ReleaseWarehouseItems(int order_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE warehouse_items SET order_id = NULL WHERE order_id = ? "
        "AND EXISTS (SELECT 1 FROM orders WHERE id = ? AND status = 'Cancelled');",
        -1, &stmt, nullptr) != SQLITE_OK) return false;
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_int(stmt, 1, order_id);
    sqlite3_bind_int(stmt, 2, order_id);
    return sqlite3_step(stmt) == SQLITE_DONE;
}
