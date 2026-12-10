#include "database.h"
#include "database_helpers.h"

#include <iostream>

Database::Database(const std::string& dbPath) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);

    if (sqlite3_open(dbPath.c_str(), &db_) != SQLITE_OK) {
        std::cerr << "Cannot open database: "
                  << (db_ != nullptr ? sqlite3_errmsg(db_) : "unknown error")
                  << '\n';

        if (db_ != nullptr) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return;
    }

    sqlite3_busy_timeout(db_, db_internal::kBusyTimeoutMs);

    if (!CreateTables()) {
        std::cerr << "Failed to create database tables\n";
    }
}

Database::~Database() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);

    if (transactionActive_) {
        Execute("ROLLBACK;");
        transactionActive_ = false;
        if (transactionLock_.owns_lock()) {
            transactionLock_.unlock();
        }
    }

    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool Database::isOpen() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return db_ != nullptr;
}

bool Database::Execute(const std::string& sql) {
    char* errorMessage = nullptr;

    const int result = sqlite3_exec(
        db_,
        sql.c_str(),
        nullptr,
        nullptr,
        &errorMessage
    );

    if (result != SQLITE_OK) {
        std::cerr << "SQL error: "
                  << (errorMessage != nullptr ? errorMessage : "unknown error")
                  << '\n';

        sqlite3_free(errorMessage);
        return false;
    }

    return true;
}

bool Database::CreateTables() {
    const char* schema = R"SQL(
        PRAGMA foreign_keys = ON;

        CREATE TABLE IF NOT EXISTS clients (
            id        INTEGER PRIMARY KEY AUTOINCREMENT,
            name      TEXT NOT NULL,
            phone     TEXT NOT NULL,
            address   TEXT NOT NULL,
            longitude REAL NOT NULL,
            latitude  REAL NOT NULL
        );

        CREATE TABLE IF NOT EXISTS client_credentials (
            client_id INTEGER PRIMARY KEY REFERENCES clients(id) ON DELETE CASCADE,
            login TEXT NOT NULL UNIQUE COLLATE NOCASE,
            password_hash TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS vehicles (
            id           INTEGER PRIMARY KEY AUTOINCREMENT,
            type         TEXT NOT NULL CHECK (type IN ('Car', 'Truck')),
            capacity_kg  REAL NOT NULL CHECK (capacity_kg > 0),
            speed_kmh    REAL NOT NULL CHECK (speed_kmh > 0),
            is_available INTEGER NOT NULL DEFAULT 1 CHECK (is_available IN (0, 1))
        );

        CREATE TABLE IF NOT EXISTS couriers (
            id        INTEGER PRIMARY KEY AUTOINCREMENT,
            name      TEXT NOT NULL,
            transport TEXT NOT NULL CHECK (transport IN ('Car', 'Truck', 'Plane')),
            available INTEGER NOT NULL DEFAULT 1 CHECK (available IN (0, 1))
        );

        CREATE TABLE IF NOT EXISTS orders (
            id           INTEGER PRIMARY KEY AUTOINCREMENT,
            client_id    INTEGER NOT NULL,
            courier_id   INTEGER,
            weight_kg    REAL NOT NULL CHECK (weight_kg >= 0),
            transport    TEXT NOT NULL CHECK (transport IN ('Car', 'Truck', 'Plane')),
            status       TEXT NOT NULL CHECK (
                status IN (
                    'Created',
                    'Assigned',
                    'InTransit',
                    'Delivered',
                    'Cancelled'
                )
            ),
            created_at   INTEGER NOT NULL,
            delivery_tariff TEXT NOT NULL DEFAULT 'Standard'
                CHECK (delivery_tariff IN ('Economy', 'Standard', 'Express')),
            delivery_price REAL NOT NULL DEFAULT 0 CHECK (delivery_price >= 0),

            FOREIGN KEY (client_id)
                REFERENCES clients(id)
                ON DELETE CASCADE,

            FOREIGN KEY (courier_id)
                REFERENCES couriers(id)
                ON DELETE SET NULL
        );

        CREATE TABLE IF NOT EXISTS routes (
            id               INTEGER PRIMARY KEY AUTOINCREMENT,
            order_id         INTEGER NOT NULL UNIQUE,
            distance_meters  REAL NOT NULL CHECK (distance_meters >= 0),
            duration_seconds REAL NOT NULL CHECK (duration_seconds >= 0),

            FOREIGN KEY (order_id)
                REFERENCES orders(id)
                ON DELETE CASCADE
        );

        CREATE TABLE IF NOT EXISTS route_checkpoints (
            order_id INTEGER NOT NULL REFERENCES orders(id) ON DELETE CASCADE,
            position INTEGER NOT NULL,
            name TEXT NOT NULL,
            fraction REAL NOT NULL CHECK (fraction > 0 AND fraction < 1),
            PRIMARY KEY (order_id, position)
        );

        CREATE TABLE IF NOT EXISTS route_geometry (
            order_id INTEGER NOT NULL REFERENCES orders(id) ON DELETE CASCADE,
            point_index INTEGER NOT NULL,
            longitude REAL NOT NULL CHECK (longitude BETWEEN -180 AND 180),
            latitude REAL NOT NULL CHECK (latitude BETWEEN -90 AND 90),
            PRIMARY KEY (order_id, point_index)
        );

        CREATE INDEX IF NOT EXISTS idx_orders_status
            ON orders(status);

        CREATE INDEX IF NOT EXISTS idx_orders_client
            ON orders(client_id);

        CREATE INDEX IF NOT EXISTS idx_couriers_available
            ON couriers(transport, available);

        CREATE INDEX IF NOT EXISTS idx_vehicles_available
            ON vehicles(type, is_available);

        CREATE TABLE IF NOT EXISTS warehouse_items (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            client_id INTEGER NOT NULL REFERENCES clients(id) ON DELETE CASCADE,
            tracking_number TEXT NOT NULL UNIQUE,
            weight_kg INTEGER NOT NULL CHECK (weight_kg BETWEEN 1 AND 50),
            registered_at INTEGER NOT NULL,
            arrives_at INTEGER NOT NULL,
            order_id INTEGER REFERENCES orders(id),
            is_real_tracking INTEGER NOT NULL DEFAULT 0,
            carrier TEXT NOT NULL DEFAULT '',
            tracking_status TEXT NOT NULL DEFAULT '',
            last_event TEXT NOT NULL DEFAULT '',
            last_synced_at INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_warehouse_client ON warehouse_items(client_id);
    )SQL";

    if (!Execute(schema)) return false;

    // Миграция баз, созданных до сохранения адреса и выбранного тарифа.
    bool has_destination = false;
    bool has_tariff = false;
    bool has_price = false;
    {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "PRAGMA table_info(orders);", -1, &stmt, nullptr) != SQLITE_OK)
            return false;
        db_internal::StatementGuard guard(stmt);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            if (db_internal::ColumnText(stmt, 1) == "destination_address")
                has_destination = true;
            else if (db_internal::ColumnText(stmt, 1) == "delivery_tariff")
                has_tariff = true;
            else if (db_internal::ColumnText(stmt, 1) == "delivery_price")
                has_price = true;
        }
    }
    if (!has_destination && !Execute(
        "ALTER TABLE orders ADD COLUMN destination_address TEXT NOT NULL DEFAULT '';"
        "UPDATE orders SET destination_address = COALESCE("
        "(SELECT address FROM clients WHERE clients.id = orders.client_id), '');")) return false;
    if (!has_tariff && !Execute(
        "ALTER TABLE orders ADD COLUMN delivery_tariff TEXT NOT NULL DEFAULT 'Standard';")) return false;
    if (!has_price && !Execute(
        "ALTER TABLE orders ADD COLUMN delivery_price REAL NOT NULL DEFAULT 0;")) return false;

    // У старых баз ограничение веса склада было 1–10 кг. Пересоздаём таблицу,
    // сохраняя существующие товары и связи с заказами.
    bool old_warehouse_weight_limit = false;
    {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_,
            "SELECT sql FROM sqlite_master WHERE type = 'table' AND name = 'warehouse_items';",
            -1, &stmt, nullptr) != SQLITE_OK) return false;
        db_internal::StatementGuard guard(stmt);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const std::string sql = db_internal::ColumnText(stmt, 0);
            old_warehouse_weight_limit = sql.find("BETWEEN 1 AND 10") != std::string::npos;
        }
    }
    if (old_warehouse_weight_limit) {
        if (!Execute("BEGIN IMMEDIATE;")) return false;
        const bool migrated = Execute(
            "CREATE TABLE warehouse_items_new ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "client_id INTEGER NOT NULL REFERENCES clients(id) ON DELETE CASCADE,"
            "tracking_number TEXT NOT NULL UNIQUE,"
            "weight_kg INTEGER NOT NULL CHECK (weight_kg BETWEEN 1 AND 50),"
            "registered_at INTEGER NOT NULL,"
            "arrives_at INTEGER NOT NULL,"
            "order_id INTEGER REFERENCES orders(id));"
            "INSERT INTO warehouse_items_new SELECT id, client_id, tracking_number, weight_kg, "
            "registered_at, arrives_at, order_id FROM warehouse_items;"
            "DROP TABLE warehouse_items;"
            "ALTER TABLE warehouse_items_new RENAME TO warehouse_items;"
            "CREATE INDEX IF NOT EXISTS idx_warehouse_client ON warehouse_items(client_id);");
        if (!migrated) {
            Execute("ROLLBACK;");
            return false;
        }
        if (!Execute("COMMIT;")) {
            Execute("ROLLBACK;");
            return false;
        }
    }

    // Миграция баз, созданных до интеграции реального трекинга (17TRACK).
    bool has_real_tracking = false;
    bool has_carrier = false;
    bool has_tracking_status = false;
    bool has_last_event = false;
    bool has_last_synced_at = false;
    {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "PRAGMA table_info(warehouse_items);", -1, &stmt, nullptr) != SQLITE_OK)
            return false;
        db_internal::StatementGuard guard(stmt);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const std::string col = db_internal::ColumnText(stmt, 1);
            if (col == "is_real_tracking") has_real_tracking = true;
            else if (col == "carrier") has_carrier = true;
            else if (col == "tracking_status") has_tracking_status = true;
            else if (col == "last_event") has_last_event = true;
            else if (col == "last_synced_at") has_last_synced_at = true;
        }
    }
    if (!has_real_tracking && !Execute(
        "ALTER TABLE warehouse_items ADD COLUMN is_real_tracking INTEGER NOT NULL DEFAULT 0;")) return false;
    if (!has_carrier && !Execute(
        "ALTER TABLE warehouse_items ADD COLUMN carrier TEXT NOT NULL DEFAULT '';")) return false;
    if (!has_tracking_status && !Execute(
        "ALTER TABLE warehouse_items ADD COLUMN tracking_status TEXT NOT NULL DEFAULT '';")) return false;
    if (!has_last_event && !Execute(
        "ALTER TABLE warehouse_items ADD COLUMN last_event TEXT NOT NULL DEFAULT '';")) return false;
    if (!has_last_synced_at && !Execute(
        "ALTER TABLE warehouse_items ADD COLUMN last_synced_at INTEGER NOT NULL DEFAULT 0;")) return false;

    return true;
}

OrderStatus Database::StatusFromString(const std::string& value) {
    if (value == "Assigned") return OrderStatus::Assigned;
    if (value == "InTransit") return OrderStatus::InTransit;
    if (value == "Delivered") return OrderStatus::Delivered;
    if (value == "Cancelled") return OrderStatus::Cancelled;
    return OrderStatus::Created;
}

Transport Database::TransportFromString(const std::string& value) {
    if (value == "Truck") return Transport::Truck;
    return Transport::Car;
}

bool Database::SeedInitialData() {
    if (!BeginTransaction()) {
        return false;
    }

    bool ok = true;

    if (GetAllVehicles().empty()) {
        ok = AddVehicle(Vehicle(0, Transport::Car, 20.0, 60.0, true)) > 0 && ok;
        ok = AddVehicle(Vehicle(0, Transport::Truck, 1000.0, 50.0, true)) > 0 && ok;
    }

    if (GetAllCouriers().empty()) {
        ok = AddCourier(Courier(0, "Иван", Transport::Car, true)) > 0 && ok;
        ok = AddCourier(Courier(0, "Петр", Transport::Truck, true)) > 0 && ok;
        ok = AddCourier(Courier(0, "Сергей", Transport::Car, true)) > 0 && ok;
        ok = AddCourier(Courier(0, "Алексей", Transport::Truck, true)) > 0 && ok;
    }

    if (!ok) {
        Rollback();
        return false;
    }

    return Commit();
}

bool Database::BeginTransaction() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);

    if (transactionActive_) {
        return false;
    }

    transactionLock_ = std::unique_lock<std::recursive_mutex>(mutex_);

    if (!Execute("BEGIN IMMEDIATE TRANSACTION;")) {
        transactionLock_.unlock();
        return false;
    }

    transactionActive_ = true;
    return true;
}

bool Database::Commit() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);

    if (!transactionActive_) {
        return false;
    }

    const bool committed = Execute("COMMIT;");
    if (!committed) {
        Execute("ROLLBACK;");
    }

    transactionActive_ = false;
    transactionLock_.unlock();
    return committed;
}

bool Database::Rollback() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);

    if (!transactionActive_) {
        return false;
    }

    const bool rolledBack = Execute("ROLLBACK;");
    transactionActive_ = false;
    transactionLock_.unlock();
    return rolledBack;
}
