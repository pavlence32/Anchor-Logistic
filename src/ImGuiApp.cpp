#include "ImGuiApp.h"

#include <cstdio>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <utility>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#if defined(__APPLE__)
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#endif

#include "LogisticService.h"
#include "events.h"
#include "interface.h"
#include "models.h"

#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"

namespace {

void glfwErrorCallback(int error, const char* description) {
    std::cerr << "GLFW ошибка (" << error << "): "
              << (description ? description : "неизвестно") << '\n';
}

std::string formatClientInfo(const Client& client) {
    const Coordinates coords = client.Get_coords();
    return "ID: " + std::to_string(client.Get_id()) +
           " | " + client.Get_name() +
           " | " + client.Get_phone() +
           " | " + client.Get_address() +
           " (" + std::to_string(coords.longitude) + ", " +
           std::to_string(coords.latitude) + ")";
}

std::string formatArrival(std::time_t timestamp) {
    const std::tm* local = std::localtime(&timestamp);
    char buffer[64]{};
    if (local) std::strftime(buffer, sizeof(buffer), "%d.%m.%Y %H:%M:%S", local);
    return buffer;
}

}  // namespace

ImGuiApp::ImGuiApp(int width, int height, std::string title,
                   LogisticService& logistics, IRepository& repo,
                   SimulationEngine* simulation,
                   ErrorDiagFn route_error_diag)
    : width_(width),
      height_(height),
      title_(std::move(title)),
      logistics_(logistics),
      repo_(repo),
      simulation_(simulation),
      route_error_diag_(std::move(route_error_diag)) {}

ImGuiApp::~ImGuiApp() {
    shutdown();
}

bool ImGuiApp::init() {
    if (initialized_) {
        return true;
    }

    glfwSetErrorCallback(glfwErrorCallback);
    if (!glfwInit()) {
        std::cerr << "Не удалось инициализировать GLFW\n";
        return false;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

    window_ = glfwCreateWindow(width_, height_, title_.c_str(), nullptr, nullptr);
    if (!window_) {
        std::cerr << "Не удалось создать окно GLFW\n";
        glfwTerminate();
        return false;
    }

    glfwMakeContextCurrent(window_);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImGui::StyleColorsDark();

    if (!loadCyrillicFont()) {
        std::cerr << "Предупреждение: шрифт с кириллицей не загружен, "
                     "используется шрифт по умолчанию\n";
    }

    ImGui_ImplGlfw_InitForOpenGL(window_, true);
#ifdef __APPLE__
    ImGui_ImplOpenGL3_Init("#version 150");
#else
    ImGui_ImplOpenGL3_Init("#version 130");
#endif

    initialized_ = true;
    return true;
}

bool ImGuiApp::loadCyrillicFont() {
    ImGuiIO& io = ImGui::GetIO();

    const char* candidates[] = {
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf"
    };

    for (const char* path : candidates) {
        if (std::filesystem::exists(path)) {
            ImFont* font = io.Fonts->AddFontFromFileTTF(
                path, 18.0f, nullptr, io.Fonts->GetGlyphRangesCyrillic());
            if (font != nullptr) {
                io.FontDefault = font;
                return true;
            }
        }
    }

    return false;
}

void ImGuiApp::pushStatusLog(const std::string& message) {
    std::lock_guard<std::mutex> lock(events_mutex_);
    recent_events_.push_back(message);
    if (recent_events_.size() > 50) {
        recent_events_.erase(recent_events_.begin());
    }
}

void ImGuiApp::refreshOrdersCache(bool force) {
    if (active_client_id_ <= 0) {
        cached_order_rows_.clear();
        cached_order_ids_.clear();
        cached_orders_client_id_ = 0;
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const bool interval_elapsed =
        (now - last_orders_refresh_) >= std::chrono::milliseconds(500);
    if (!force && cached_orders_client_id_ == active_client_id_ &&
        !interval_elapsed) {
        return;
    }

    const std::vector<Order> orders = repo_.getOrdersByClient(active_client_id_);
    cached_order_rows_.clear();
    cached_order_ids_.clear();
    cached_order_rows_.reserve(orders.size() * 5);
    cached_order_ids_.reserve(orders.size());

    for (const Order& order : orders) {
        char weight_buf[32]{};
        char dist_buf[32]{};
        std::snprintf(weight_buf, sizeof(weight_buf), "%.2f",
                      order.Get_weight_kg());
        std::snprintf(dist_buf, sizeof(dist_buf), "%.2f",
                      order.Get_route().distance_m / 1000.0);

        cached_order_ids_.push_back(order.Get_id());
        cached_order_rows_.push_back(std::to_string(order.Get_id()));
        cached_order_rows_.push_back(weight_buf);
        cached_order_rows_.push_back(toString(order.Get_transport()));
        cached_order_rows_.push_back(dist_buf);
        cached_order_rows_.push_back(toString(order.Get_status()));
    }

    cached_orders_client_id_ = active_client_id_;
    last_orders_refresh_ = now;
}

void ImGuiApp::renderAddressInput(const char* label, AddressInput& input) {
    ImGui::PushID(label);
    ImGui::SetNextItemWidth(520.0f);
    const bool edited = ImGui::InputText(label, input.text, sizeof(input.text));
    const bool field_hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActivated()) input.open = true;
    // InputText может вернуть старый текст в кадре потери фокуса. Применяем выбор
    // после обработки этого состояния, чтобы он не перезаписал выбранный адрес.
    const bool applying_selection = input.pending_selection.has_value();
    if (applying_selection) {
        input.selected = std::move(input.pending_selection);
        input.pending_selection.reset();
        std::snprintf(input.text, sizeof(input.text), "%s", input.selected->label.c_str());
        input.query = input.selected->label;
        input.error.clear();
        input.open = false;
    }
    const auto now = std::chrono::steady_clock::now();
    const std::string text(input.text);
    if (!applying_selection && (edited || text != input.query)) {
        input.query = text;
        input.changed_at = now;
        input.selected.reset();
        input.error.clear();
        if (!input.pending.valid()) input.requested_query.clear();
        input.open = true;
        // Немедленно фильтруем уже найденные адреса регулярными выражениями.
        input.suggestions.erase(std::remove_if(input.suggestions.begin(), input.suggestions.end(),
            [&](const AddressSuggestion& item) { return !AddressSuggestions::matches(text, item.label); }),
            input.suggestions.end());
    }

    if (input.pending.valid() &&
        input.pending.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try {
            auto result = input.pending.get();
            // Ответ на старый запрос не должен заменять подсказки нового ввода.
            if (input.requested_query == input.query && !input.selected) {
                input.suggestions = std::move(result.addresses);
                input.error = std::move(result.error);
            } else if (input.requested_query != input.query) {
                input.requested_query.clear();
            }
        } catch (const std::exception&) {
            if (input.requested_query == input.query)
                input.error = "Подсказки недоступны. Введите адрес вручную.";
        }
    }

    const auto characters = std::count_if(text.begin(), text.end(),
        [](unsigned char c) { return (c & 0xc0) != 0x80 && c != ' '; });
    if (input.open && characters >= 3 && !input.selected && !input.pending.valid() &&
        input.requested_query != input.query &&
        now - input.changed_at >= std::chrono::milliseconds(600) &&
        now - input.requested_at >= std::chrono::seconds(1)) {
        input.requested_query = input.query;
        input.requested_at = now;
        input.pending = std::async(std::launch::async,
            [query = input.query] { return AddressSuggestions::search(query); });
    }

    if (input.open && !input.selected) {
        if (characters < 3) {
            ImGui::TextDisabled("Введите минимум 3 символа: город, улица, дом");
        } else {
            ImGui::BeginChild("AddressResults", ImVec2(0, 180), true);
            if (!input.error.empty()) {
                ImGui::TextWrapped("%s", input.error.c_str());
                if (ImGui::SmallButton("Повторить поиск")) input.requested_query.clear();
            } else if (input.pending.valid() || input.requested_query != input.query) {
                ImGui::TextDisabled("Поиск адресов...");
            } else if (input.suggestions.empty()) {
                ImGui::TextWrapped("Адреса не найдены. Уточните город, улицу и номер дома.");
            }
            for (std::size_t i = 0; i < input.suggestions.size(); ++i) {
                const auto& suggestion = input.suggestions[i];
                ImGui::PushID(static_cast<int>(i));
                const bool fits = suggestion.label.size() < sizeof(input.text);
                ImGui::BeginDisabled(!fits);
                // Скрытый ID отделён от текста: символы ## в адресе не меняют подпись.
                const float height = ImGui::CalcTextSize(suggestion.label.c_str(), nullptr,
                    false, ImGui::GetContentRegionAvail().x).y;
                const ImVec2 position = ImGui::GetCursorPos();
                const bool activated = ImGui::Selectable("##address", false, 0, ImVec2(0, height));
                // Выбираем и по нажатию: потеря фокуса поля или обновление выдачи
                // между нажатием и отпусканием мыши не должны терять клик.
                const bool chosen = activated || (fits && ImGui::IsItemHovered(
                    ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseClicked(0));
                const ImVec2 next_position = ImGui::GetCursorPos();
                ImGui::SetCursorPos(position);
                ImGui::TextWrapped("%s", suggestion.label.c_str());
                ImGui::SetCursorPos(next_position);
                ImGui::EndDisabled();
                ImGui::PopID();
                if (chosen) {
                    std::snprintf(input.text, sizeof(input.text), "%s", suggestion.label.c_str());
                    input.query = suggestion.label;
                    input.selected = suggestion;
                    input.pending_selection = suggestion;
                    input.open = false;
                    break;
                }
            }
            const bool list_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            ImGui::EndChild();
            if (ImGui::IsMouseClicked(0) && !field_hovered && !list_hovered)
                input.open = false;
        }
    }
    ImGui::PopID();
}

void ImGuiApp::renderClientSection() {
    ImGui::Text("Добро пожаловать в Anchor Logistic");
    ImGui::Separator();

    if (!registration_mode_) {
    ImGui::TextWrapped("Введите свой ID, чтобы войти в личный кабинет.");
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputInt("ID клиента", &client_id_input_);
    ImGui::SameLine();
    if (ImGui::Button("Войти")) {
        Client client;
        if (logistics_.findClient(client_id_input_, client)) {
            active_client_id_ = client.Get_id();
            active_client_info_ = formatClientInfo(client);
            client_status_message_ = "Клиент найден и выбран.";
            client_status_is_error_ = false;
            refreshOrdersCache(true);
        } else {
            active_client_id_ = 0;
            active_client_info_.clear();
            client_status_message_ =
                "Клиент с таким ID не найден. Можно зарегистрировать нового ниже.";
            client_status_is_error_ = true;
            refreshOrdersCache(true);
        }
    }

    if (ImGui::Button("Нет аккаунта? Зарегистрироваться")) {
        registration_mode_ = true;
        client_status_message_.clear();
    }
    } else {
    ImGui::Spacing();
    ImGui::Text("Регистрация нового клиента");
    ImGui::SetNextItemWidth(320.0f);
    ImGui::InputText("Имя", reg_name_, sizeof(reg_name_));
    ImGui::SetNextItemWidth(320.0f);
    ImGui::InputText("Телефон", reg_phone_, sizeof(reg_phone_));
    renderAddressInput("Ваш адрес", reg_address_);

    if (ImGui::Button("Зарегистрировать")) {
        try {
            const int new_id = logistics_.registerClient(
                reg_name_, reg_phone_, reg_address_.text,
                reg_address_.selected ? &reg_address_.selected->coordinates : nullptr);
            client_id_input_ = new_id;
            active_client_id_ = 0;
            registration_mode_ = false;

            Client client;
            if (logistics_.findClient(new_id, client)) {
                active_client_info_ = formatClientInfo(client);
            } else {
                active_client_info_ = "ID: " + std::to_string(new_id);
            }

            reg_name_[0] = '\0';
            reg_phone_[0] = '\0';
            reg_address_.text[0] = '\0';
            reg_address_.selected.reset();
            reg_address_.pending_selection.reset();
            reg_address_.open = false;
            client_status_message_ =
                "Ваш ID: " + std::to_string(new_id) +
                ". Сохраните его для следующего входа. Теперь нажмите «Войти».";
            client_status_is_error_ = false;
            refreshOrdersCache(true);
        } catch (const ClientAlreadyRegistered& e) {
            client_id_input_ = e.clientId();
            registration_mode_ = false;
            client_status_message_ = std::string(e.what()) + ". Нажмите «Войти».";
            client_status_is_error_ = false;
        } catch (const std::invalid_argument& e) {
            client_status_message_ = std::string("Ошибка ввода: ") + e.what();
            client_status_is_error_ = true;
        } catch (const std::runtime_error& e) {
            client_status_message_ = std::string("Ошибка регистрации: ") + e.what();
            client_status_is_error_ = true;
        }
    }
    if (ImGui::Button("Назад ко входу")) {
        registration_mode_ = false;
        client_status_message_.clear();
    }
    }

    if (!client_status_message_.empty()) {
        ImVec4 color = client_status_is_error_
                           ? ImVec4(0.95f, 0.35f, 0.35f, 1.0f)
                           : ImVec4(0.35f, 0.85f, 0.45f, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextWrapped("%s", client_status_message_.c_str());
        ImGui::PopStyleColor();
    }
}

void ImGuiApp::renderWarehouseSection() {
    ImGui::Text("Мой склад");
    ImGui::TextWrapped("Добавьте трек-номер товара.");
    ImGui::SetNextItemWidth(400);
    ImGui::InputText("Трек-номер", tracking_input_, sizeof(tracking_input_));
    if (ImGui::Button("Добавить товар")) {
        try {
            const auto item = logistics_.registerWarehouseItem(active_client_id_, tracking_input_);
            warehouse_message_ = "Товар " + item.tracking_number + ", вес " +
                std::to_string(item.weight_kg) + " кг. Прибудет: " + formatArrival(item.arrives_at);
            tracking_input_[0] = '\0';
        } catch (const std::exception& error) {
            warehouse_message_ = error.what();
        }
    }
    if (!warehouse_message_.empty()) ImGui::TextWrapped("%s", warehouse_message_.c_str());
    const auto items = repo_.getWarehouseItems(active_client_id_);
    if (items.empty()) ImGui::TextDisabled("Товаров пока нет. Добавьте первый трек-номер.");
    const auto now = std::time(nullptr);
    for (const auto& item : items) {
        ImGui::Separator();
        ImGui::Text("%s | %d кг", item.tracking_number.c_str(), item.weight_kg);
        if (item.order_id > 0) {
            ImGui::Text("В составе посылки #%d", item.order_id);
        } else if (item.available(now)) {
            ImGui::Text("На складе — доступен для отправки");
        } else {
            ImGui::Text("Прибудет на склад: %s | Осталось %lld сек.",
                formatArrival(item.arrives_at).c_str(), static_cast<long long>(item.arrives_at - now));
            const float progress = 1.0f - static_cast<float>(item.arrives_at - now) /
                static_cast<float>(item.arrives_at - item.registered_at);
            ImGui::ProgressBar(std::clamp(progress, 0.0f, 1.0f));
        }
    }
}

void ImGuiApp::renderOrderSection() {
    ImGui::Spacing();
    ImGui::Text("Отправить посылку");
    ImGui::TextWrapped("Доставка со склада в Минске на выбранный адрес. "
                       "Подготовка: 30 секунд.");
    ImGui::Separator();

    if (active_client_id_ <= 0) {
        ImGui::TextDisabled(
            "Сначала найдите или зарегистрируйте клиента в блоке выше.");
        return;
    }

    ImGui::Text("Клиент для заказа: ID %d", active_client_id_);
    const auto items = repo_.getWarehouseItems(active_client_id_);
    selected_item_ids_.erase(std::remove_if(selected_item_ids_.begin(), selected_item_ids_.end(),
        [&](int id) {
            return std::none_of(items.begin(), items.end(),
                [id](const WarehouseItem& item) { return item.id == id && item.available(); });
        }), selected_item_ids_.end());
    ImGui::Text("Выберите товары, уже прибывшие на склад:");
    order_weight_kg_ = 0;
    int available_count = 0;
    for (const auto& item : items) {
        if (!item.available()) continue;
        ++available_count;
        auto selected = std::find(selected_item_ids_.begin(), selected_item_ids_.end(), item.id);
        bool checked = selected != selected_item_ids_.end();
        ImGui::PushID(item.id);
        const std::string label = item.tracking_number + " | " + std::to_string(item.weight_kg) + " кг";
        if (ImGui::Checkbox(label.c_str(), &checked)) {
            if (checked) selected_item_ids_.push_back(item.id);
            else selected_item_ids_.erase(selected);
        }
        ImGui::PopID();
        if (checked) order_weight_kg_ += item.weight_kg;
    }
    if (available_count == 0) ImGui::TextDisabled("Нет доступных товаров. Добавьте их в разделе «Мой склад» и дождитесь прибытия.");
    const auto extra = LogisticService::weightDelay(order_weight_kg_);
    ImGui::Text("Общий вес: %.0f кг | Дополнительное время: %lld ч.",
        order_weight_kg_, static_cast<long long>(extra.count()));
    ImGui::Spacing();
    ImGui::Text("Куда отправить посылку?");
    if (ImGui::RadioButton("На мой адрес", use_account_address_))
        use_account_address_ = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("На другой адрес", !use_account_address_))
        use_account_address_ = false;
    if (use_account_address_) {
        Client client;
        if (logistics_.findClient(active_client_id_, client))
            ImGui::TextWrapped("Адрес доставки: %s", client.Get_address().c_str());
    } else {
        renderAddressInput("Адрес получателя", delivery_address_);
    }

    ImGui::BeginDisabled(selected_item_ids_.empty());
    if (ImGui::Button("Отправить посылку##submit")) {
        try {
            if (!use_account_address_ && delivery_address_.text[0] == '\0')
                throw std::invalid_argument("Укажите адрес доставки");
            const int order_id =
                logistics_.createShipment(active_client_id_, selected_item_ids_,
                    use_account_address_ ? "" : delivery_address_.text,
                    !use_account_address_ && delivery_address_.selected
                        ? &delivery_address_.selected->coordinates : nullptr);

            if (simulation_ != nullptr) {
                simulation_->enqueue(order_id);
            }

            cancel_order_id_input_ = order_id;
            order_status_message_ =
                "Заказ создан, ID: " + std::to_string(order_id);
            order_status_is_error_ = false;
            pushStatusLog("Создан заказ #" + std::to_string(order_id));
            refreshOrdersCache(true);
            selected_item_ids_.clear();
        } catch (const std::invalid_argument& e) {
            order_status_message_ =
                std::string("Ошибка данных заказа: ") + e.what();
            order_status_is_error_ = true;
        } catch (const std::runtime_error& e) {
            std::string details = e.what();
            if (route_error_diag_) {
                const std::string router_err = route_error_diag_();
                if (!router_err.empty()) {
                    details += " (" + router_err + ")";
                }
            }
            order_status_message_ = "Не удалось создать заказ: " + details;
            order_status_is_error_ = true;
            pushStatusLog("Ошибка создания заказа: " + details);
        }
    }
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputInt("ID заказа для отмены", &cancel_order_id_input_);
    ImGui::SameLine();
    if (ImGui::Button("Отменить заказ")) {
        try {
            Order order;
            if (!repo_.findOrder(cancel_order_id_input_, order) ||
                order.Get_client_id() != active_client_id_) {
                throw std::invalid_argument("Посылка не найдена в вашем аккаунте");
            }
            logistics_.cancelOrder(cancel_order_id_input_);
            order_status_message_ =
                "Заказ #" + std::to_string(cancel_order_id_input_) + " отменён.";
            order_status_is_error_ = false;
            pushStatusLog("Отменён заказ #" +
                          std::to_string(cancel_order_id_input_));
            refreshOrdersCache(true);
        } catch (const std::invalid_argument& e) {
            order_status_message_ = std::string("Ошибка отмены: ") + e.what();
            order_status_is_error_ = true;
        } catch (const std::logic_error& e) {
            order_status_message_ =
                std::string("Нельзя отменить заказ: ") + e.what();
            order_status_is_error_ = true;
        } catch (const std::runtime_error& e) {
            order_status_message_ =
                std::string("Ошибка при отмене заказа: ") + e.what();
            order_status_is_error_ = true;
        }
    }

    if (!order_status_message_.empty()) {
        ImVec4 color = order_status_is_error_
                           ? ImVec4(0.95f, 0.35f, 0.35f, 1.0f)
                           : ImVec4(0.35f, 0.85f, 0.45f, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextWrapped("%s", order_status_message_.c_str());
        ImGui::PopStyleColor();
    }
}

void ImGuiApp::renderOrdersTableSection() {
    ImGui::Spacing();
    ImGui::Text("Где моя посылка");
    ImGui::TextWrapped("Расчётное положение по времени доставки. "
                       "Время учитывается и при закрытой программе.");
    ImGui::Separator();

    if (active_client_id_ <= 0) {
        ImGui::TextDisabled("Выберите клиента, чтобы просмотреть его заказы.");
        return;
    }

    if (ImGui::Button("Обновить список заказов")) {
        refreshOrdersCache(true);
        order_status_message_ = "Список заказов обновлён.";
        order_status_is_error_ = false;
    } else {
        refreshOrdersCache(false);
    }

    if (ImGui::BeginTable("ClientOrdersTable", 6,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_Resizable,
                          ImVec2(0.0f, 175.0f))) {
        ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 55.0f);
        ImGui::TableSetupColumn("Вес (кг)", ImGuiTableColumnFlags_WidthFixed,
                                90.0f);
        ImGui::TableSetupColumn("Транспорт", ImGuiTableColumnFlags_WidthFixed,
                                200.0f);
        ImGui::TableSetupColumn("Дистанция (км)",
                                ImGuiTableColumnFlags_WidthFixed, 125.0f);
        ImGui::TableSetupColumn("Статус", ImGuiTableColumnFlags_WidthFixed,
                                120.0f);
        ImGui::TableSetupColumn("Действие", ImGuiTableColumnFlags_WidthFixed,
                                100.0f);
        ImGui::TableHeadersRow();

        for (std::size_t i = 0; i < cached_order_ids_.size(); ++i) {
            const std::size_t base = i * 5;
            const int order_id = cached_order_ids_[i];

            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(cached_order_rows_[base + 0].c_str());

            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(cached_order_rows_[base + 1].c_str());

            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(cached_order_rows_[base + 2].c_str());

            ImGui::TableSetColumnIndex(3);
            ImGui::TextUnformatted(cached_order_rows_[base + 3].c_str());

            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(cached_order_rows_[base + 4].c_str());

            ImGui::TableSetColumnIndex(5);
            const std::string label = "Выбрать##" + std::to_string(order_id);
            if (ImGui::SmallButton(label.c_str())) {
                cancel_order_id_input_ = order_id;
            }
        }

        ImGui::EndTable();
    }
    if (cached_order_ids_.empty()) {
        ImGui::TextDisabled("У вас пока нет посылок.");
    }
    for (const Order& order : repo_.getOrdersByClient(active_client_id_)) {
        ImGui::PushID(order.Get_id());
        ImGui::Separator();
        ImGui::Text("Посылка #%d", order.Get_id());
        ImGui::TextWrapped("Адрес доставки: %s", order.Get_destination_address().c_str());
        const auto extra = LogisticService::weightDelay(order.Get_weight_kg());
        ImGui::Text("Вес: %.0f кг | Надбавка ко времени: %lld ч.", order.Get_weight_kg(),
            static_cast<long long>(extra.count()));
        for (const auto& item : repo_.getWarehouseItems(active_client_id_)) {
            if (item.order_id == order.Get_id())
                ImGui::BulletText("%s — %d кг", item.tracking_number.c_str(), item.weight_kg);
        }
        switch (order.Get_status()) {
        case OrderStatus::Created:
        case OrderStatus::Assigned:
            ImGui::Text("На складе: подготовка к отправке");
            break;
        case OrderStatus::InTransit:
            ImGui::Text("У курьера: в пути к адресу доставки");
            if (simulation_) {
                const double progress = simulation_->deliveryProgress(order);
                ImGui::ProgressBar(static_cast<float>(progress));
                ImGui::Text("Осталось примерно %.0f сек. | Пройдено %.1f км",
                    (1.0 - progress) * simulation_->deliveryDelay(order).count() / 1000.0,
                    progress * order.Get_route().distance_m / 1000.0);
            }
            break;
        case OrderStatus::Delivered:
            ImGui::Text("Доставлена получателю");
            break;
        case OrderStatus::Cancelled:
            ImGui::Text("Отправка отменена");
            break;
        }
        ImGui::PopID();
    }
}

void ImGuiApp::renderSimulationSection() {
    if (simulation_ == nullptr) {
        return;
    }

    ImGui::Spacing();
    ImGui::Text("4. Симуляция доставки и журнал событий");
    ImGui::Separator();

    const bool is_running = simulation_->running();
    ImGui::Text("Состояние симуляции: %s",
                is_running ? "Запущена" : "Остановлена");

    if (!is_running && ImGui::Button("Запустить симуляцию")) {
        simulation_->start();
        pushStatusLog("Симуляция запущена.");
    }
    ImGui::SameLine();
    if (is_running && ImGui::Button("Остановить симуляцию")) {
        simulation_->stop();
        pushStatusLog("Симуляция остановлена.");
    }
    ImGui::SameLine();
    if (ImGui::Button("Возобновить активные заказы")) {
        simulation_->resumeActiveOrders();
        pushStatusLog("Запрошено возобновление активных заказов.");
    }

    ImGui::BeginChild("StatusEventsLog", ImVec2(0.0f, 120.0f), true);
    {
        std::lock_guard<std::mutex> lock(events_mutex_);
        for (const auto& line : recent_events_) {
            ImGui::TextUnformatted(line.c_str());
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::EndChild();
}

void ImGuiApp::renderFrame() {
    ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(980.0f, 740.0f), ImGuiCond_FirstUseEver);

    ImGui::Begin("Anchor Logistic");
    if (active_client_id_ <= 0) {
        renderClientSection();
    } else {
        ImGui::TextWrapped("%s", active_client_info_.c_str());
        ImGui::Separator();
        if (ImGui::Button("Где посылка")) page_ = 1;
        ImGui::SameLine();
        if (ImGui::Button("Отправить посылку")) page_ = 2;
        ImGui::SameLine();
        if (ImGui::Button("Мой склад / Добавить товар")) page_ = 3;
        ImGui::SameLine();
        if (ImGui::Button("Выйти")) {
            active_client_id_ = 0;
            active_client_info_.clear();
            client_status_message_.clear();
            order_status_message_.clear();
            client_id_input_ = 0;
            cancel_order_id_input_ = 0;
            order_weight_kg_ = 1.0;
            selected_item_ids_.clear();
            warehouse_message_.clear();
            tracking_input_[0] = '\0';
            use_account_address_ = true;
            delivery_address_.text[0] = '\0';
            delivery_address_.query.clear();
            delivery_address_.selected.reset();
            delivery_address_.pending_selection.reset();
            delivery_address_.suggestions.clear();
            if (!delivery_address_.pending.valid()) delivery_address_.requested_query.clear();
            delivery_address_.open = false;
            page_ = 0;
            refreshOrdersCache(true);
        } else if (page_ == 1) {
            renderOrdersTableSection();
        } else if (page_ == 2) {
            renderOrderSection();
        } else if (page_ == 3) {
            renderWarehouseSection();
        } else {
            ImGui::Spacing();
            ImGui::TextWrapped("Добавьте товары в «Мой склад», дождитесь их прибытия, "
                "затем соберите посылку в разделе «Отправить посылку». "
                "Её доставку можно посмотреть в разделе «Где посылка».");
        }
    }
    ImGui::End();
}

void ImGuiApp::run() {
    if (!initialized_ && !init()) {
        return;
    }

    while (!glfwWindowShouldClose(window_)) {
        glfwPollEvents();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        renderFrame();

        ImGui::Render();
        int display_w = 0;
        int display_h = 0;
        glfwGetFramebufferSize(window_, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.10f, 0.12f, 0.16f, 1.00f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window_);
    }
}

void ImGuiApp::shutdown() {
    if (!initialized_) {
        return;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    if (window_ != nullptr) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
    }

    glfwTerminate();
    initialized_ = false;
}
