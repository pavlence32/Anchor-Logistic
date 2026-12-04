#include "database.h"
#include "database_helpers.h"

#include <stdexcept>

void Database::InsertCredentials(int client_id, const ClientCredentials& credentials) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO client_credentials (client_id, login, password_hash) VALUES (?, ?, ?);",
            -1, &stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось подготовить сохранение учётных данных");
    db_internal::StatementGuard guard(stmt);
    const auto login = auth::normalizeLogin(credentials.login);
    sqlite3_bind_int(stmt, 1, client_id);
    sqlite3_bind_text(stmt, 2, login.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, credentials.password_hash.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) != SQLITE_DONE) {
        if (sqlite3_extended_errcode(db_) == SQLITE_CONSTRAINT_UNIQUE)
            throw std::invalid_argument("Этот логин уже занят");
        throw std::runtime_error("Не удалось сохранить учётные данные (возможно, они уже назначены)");
    }
}

int Database::AddClientWithCredentials(const Client& client, const ClientCredentials& credentials) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!BeginTransaction()) throw std::runtime_error("Не удалось начать регистрацию");
    try {
        // Проверка в транзакции защищает и от регистрации из другого процесса.
        if (GetClientByPhone(client.Get_phone()))
            throw std::invalid_argument("Этот телефон уже зарегистрирован");
        const int id = AddClient(client);
        if (id <= 0) throw std::runtime_error("Не удалось сохранить клиента");
        InsertCredentials(id, credentials);
        if (!Commit()) throw std::runtime_error("Не удалось завершить регистрацию");
        return id;
    } catch (...) {
        Rollback();
        throw;
    }
}

std::optional<ClientCredentials> Database::GetCredentials(const std::string& login) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_,
            "SELECT client_id, login, password_hash FROM client_credentials WHERE login = ?;",
            -1, &stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось прочитать учётные данные");
    db_internal::StatementGuard guard(stmt);
    sqlite3_bind_text(stmt, 1, login.c_str(), -1, SQLITE_TRANSIENT);
    const int result = sqlite3_step(stmt);
    if (result == SQLITE_ROW)
        return ClientCredentials{sqlite3_column_int(stmt, 0),
            db_internal::ColumnText(stmt, 1), db_internal::ColumnText(stmt, 2)};
    if (result != SQLITE_DONE) throw std::runtime_error("Ошибка чтения учётных данных");
    return std::nullopt;
}

void Database::InitializeCredentials(int client_id, const std::string& login,
                                     const std::string& password) {
    const ClientCredentials credentials{client_id, auth::normalizeLogin(login), auth::hashPassword(password)};
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!GetClient(client_id)) throw std::invalid_argument("Клиент с таким ID не найден");
    InsertCredentials(client_id, credentials);
}
