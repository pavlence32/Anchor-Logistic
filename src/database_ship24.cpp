#include "database.h"
#include "database_helpers.h"

#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string eventKey(const Ship24Event& event) {
    if (!event.event_id.empty()) {
        return "id:" + event.event_id;
    }

    // Если перевозчик не прислал eventId, строим устойчивый ключ из полей
    // события. Это не даёт истории раздуваться при повторных запросах.
    std::string key = "dt:";
    key += event.occurrence_datetime;
    if (event.occurrence_datetime.empty()) {
        key += std::to_string(event.occurred_at);
    }
    key += "|sc:";
    key += event.status_code;
    key += "|sm:";
    key += event.status_milestone;
    key += "|loc:";
    key += event.location;
    key += "|desc:";
    key += event.description;
    return key;
}

Ship24Event readEvent(sqlite3_stmt* stmt) {
    Ship24Event event;
    event.event_id = db_internal::ColumnText(stmt, 1);
    event.occurrence_datetime = db_internal::ColumnText(stmt, 2);
    event.occurred_at = static_cast<std::time_t>(sqlite3_column_int64(stmt, 3));
    event.order = sqlite3_column_int(stmt, 4);
    event.location = db_internal::ColumnText(stmt, 5);
    event.description = db_internal::ColumnText(stmt, 6);
    event.status_code = db_internal::ColumnText(stmt, 7);
    event.status_category = db_internal::ColumnText(stmt, 8);
    event.status_milestone = db_internal::ColumnText(stmt, 9);
    return event;
}

void readEvents(sqlite3* db, int tracking_id, std::vector<Ship24Event>& out) {
    const char* sql =
        "SELECT id, event_id, occurrence_datetime, occurred_at, event_order, "
        "location, description, status_code, status_category, status_milestone "
        "FROM ship24_events WHERE tracking_id = ? "
        "ORDER BY event_order ASC, id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return;
    }
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_int(stmt, 1, tracking_id);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(readEvent(stmt));
    }
}

Ship24StoredTracking readTracking(sqlite3_stmt* stmt) {
    Ship24StoredTracking record;
    record.id = sqlite3_column_int(stmt, 0);
    record.client_id = sqlite3_column_int(stmt, 1);
    record.tracking.tracking_number = db_internal::ColumnText(stmt, 2);
    record.tracking.tracker_id = db_internal::ColumnText(stmt, 3);
    record.tracking.courier_code = db_internal::ColumnText(stmt, 4);
    record.tracking.status_milestone = db_internal::ColumnText(stmt, 5);
    record.tracking.status_code = db_internal::ColumnText(stmt, 6);
    record.tracking.status_category = db_internal::ColumnText(stmt, 7);
    record.tracking.updated_at =
        static_cast<std::time_t>(sqlite3_column_int64(stmt, 8));
    return record;
}

const char* kTrackingSelect =
    "SELECT id, client_id, tracking_number, tracker_id, courier_code, "
    "status_milestone, status_code, status_category, updated_at "
    "FROM ship24_trackings ";

}  // namespace

std::optional<Ship24StoredTracking> Database::GetShip24Tracking(
    int client_id, const std::string& tracking_number) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (db_ == nullptr || client_id <= 0 || tracking_number.empty()) {
        return std::nullopt;
    }

    const std::string sql =
        std::string(kTrackingSelect) +
        "WHERE client_id = ? AND tracking_number = ? LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_int(stmt, 1, client_id);
    sqlite3_bind_text(stmt, 2, tracking_number.c_str(), -1, SQLITE_TRANSIENT);

    if (sqlite3_step(stmt) != SQLITE_ROW) {
        return std::nullopt;
    }

    Ship24StoredTracking record = readTracking(stmt);
    readEvents(db_, record.id, record.tracking.events);
    return record;
}

std::vector<Ship24StoredTracking> Database::GetShip24Trackings(int client_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<Ship24StoredTracking> records;
    if (db_ == nullptr || client_id <= 0) {
        return records;
    }

    const std::string sql =
        std::string(kTrackingSelect) +
        "WHERE client_id = ? ORDER BY updated_at DESC, id DESC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return records;
    }
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_int(stmt, 1, client_id);

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        Ship24StoredTracking record = readTracking(stmt);
        readEvents(db_, record.id, record.tracking.events);
        records.push_back(std::move(record));
    }
    return records;
}

bool Database::SaveShip24Tracking(const Ship24StoredTracking& record) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (db_ == nullptr || record.client_id <= 0 ||
        record.tracking.tracking_number.empty()) {
        return false;
    }

    const bool own_transaction = !transactionActive_;
    if (own_transaction) {
        if (!BeginTransaction()) {
            return false;
        }
    } else if (!Execute("SAVEPOINT ship24_save;")) {
        return false;
    }

    const auto fail = [&]() {
        if (own_transaction) {
            Rollback();
        } else {
            Execute("ROLLBACK TO SAVEPOINT ship24_save;");
            Execute("RELEASE SAVEPOINT ship24_save;");
        }
        return false;
    };

    const Ship24Tracking& tracking = record.tracking;
    const char* upsertTracking =
        "INSERT INTO ship24_trackings "
        "(client_id, tracking_number, tracker_id, courier_code, "
        " status_milestone, status_code, status_category, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(client_id, tracking_number) DO UPDATE SET "
        " tracker_id = CASE WHEN excluded.tracker_id <> '' "
        "                   THEN excluded.tracker_id "
        "                   ELSE ship24_trackings.tracker_id END, "
        " courier_code = CASE WHEN excluded.courier_code <> '' "
        "                     THEN excluded.courier_code "
        "                     ELSE ship24_trackings.courier_code END, "
        " status_milestone = CASE WHEN excluded.status_milestone <> '' "
        "                         THEN excluded.status_milestone "
        "                         ELSE ship24_trackings.status_milestone END, "
        " status_code = CASE WHEN excluded.status_code <> '' "
        "                    THEN excluded.status_code "
        "                    ELSE ship24_trackings.status_code END, "
        " status_category = CASE WHEN excluded.status_category <> '' "
        "                       THEN excluded.status_category "
        "                       ELSE ship24_trackings.status_category END, "
        " updated_at = MAX(ship24_trackings.updated_at, excluded.updated_at);";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, upsertTracking, -1, &stmt, nullptr) != SQLITE_OK) {
        return fail();
    }
    {
        db_internal::StatementGuard guard(stmt);
        sqlite3_bind_int(stmt, 1, record.client_id);
        sqlite3_bind_text(stmt, 2, tracking.tracking_number.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, tracking.tracker_id.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 4, tracking.courier_code.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 5, tracking.status_milestone.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 6, tracking.status_code.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 7, tracking.status_category.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 8,
                           static_cast<sqlite3_int64>(tracking.updated_at));
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            return fail();
        }
    }

    int tracking_id = 0;
    {
        const char* selectId =
            "SELECT id FROM ship24_trackings "
            "WHERE client_id = ? AND tracking_number = ? LIMIT 1;";
        sqlite3_stmt* id_stmt = nullptr;
        if (sqlite3_prepare_v2(db_, selectId, -1, &id_stmt, nullptr) != SQLITE_OK) {
            return fail();
        }
        db_internal::StatementGuard guard(id_stmt);
        sqlite3_bind_int(id_stmt, 1, record.client_id);
        sqlite3_bind_text(id_stmt, 2, tracking.tracking_number.c_str(), -1,
                          SQLITE_TRANSIENT);
        if (sqlite3_step(id_stmt) != SQLITE_ROW) {
            return fail();
        }
        tracking_id = sqlite3_column_int(id_stmt, 0);
    }
    if (tracking_id <= 0) {
        return fail();
    }

    const char* upsertEvent =
        "INSERT INTO ship24_events "
        "(tracking_id, event_key, event_id, occurrence_datetime, occurred_at, "
        " event_order, location, description, status_code, status_category, "
        " status_milestone) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(tracking_id, event_key) DO UPDATE SET "
        " event_id = excluded.event_id, "
        " occurrence_datetime = excluded.occurrence_datetime, "
        " occurred_at = excluded.occurred_at, "
        " event_order = excluded.event_order, "
        " location = excluded.location, "
        " description = excluded.description, "
        " status_code = excluded.status_code, "
        " status_category = excluded.status_category, "
        " status_milestone = excluded.status_milestone;";

    for (const Ship24Event& event : tracking.events) {
        sqlite3_stmt* event_stmt = nullptr;
        if (sqlite3_prepare_v2(db_, upsertEvent, -1, &event_stmt, nullptr) !=
            SQLITE_OK) {
            return fail();
        }
        db_internal::StatementGuard guard(event_stmt);
        sqlite3_bind_int(event_stmt, 1, tracking_id);
        const std::string key = eventKey(event);
        sqlite3_bind_text(event_stmt, 2, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(event_stmt, 3, event.event_id.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(event_stmt, 4, event.occurrence_datetime.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_int64(event_stmt, 5,
                           static_cast<sqlite3_int64>(event.occurred_at));
        sqlite3_bind_int(event_stmt, 6, event.order);
        sqlite3_bind_text(event_stmt, 7, event.location.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(event_stmt, 8, event.description.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(event_stmt, 9, event.status_code.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(event_stmt, 10, event.status_category.c_str(), -1,
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(event_stmt, 11, event.status_milestone.c_str(), -1,
                          SQLITE_TRANSIENT);
        if (sqlite3_step(event_stmt) != SQLITE_DONE) {
            return fail();
        }
    }

    if (own_transaction) {
        return Commit();
    }
    return Execute("RELEASE SAVEPOINT ship24_save;");
}
