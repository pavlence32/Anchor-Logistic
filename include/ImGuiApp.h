#pragma once

#include <chrono>
#include <array>
#include <functional>
#include <future>
#include <optional>
#include <mutex>
#include <memory>
#include <string>
#include <vector>

#include "AddressSuggestions.h"
#include "models.h"

struct ImFont;
class IRepository;
class LogisticService;
class SimulationEngine;
class RouteMapView;
struct GLFWwindow;

class ImGuiApp {
public:
    using ErrorDiagFn = std::function<std::string()>;

    ImGuiApp(int width, int height, std::string title,
             LogisticService& logistics, IRepository& repo,
             SimulationEngine* simulation = nullptr,
             ErrorDiagFn route_error_diag = nullptr);
    ~ImGuiApp();

    ImGuiApp(const ImGuiApp&) = delete;
    ImGuiApp& operator=(const ImGuiApp&) = delete;

    bool init();
    void run();
    void shutdown();
    void pushStatusLog(const std::string& message);

private:
    enum class Page {
        Orders,
        Shipment,
        Warehouse,
        Journal
    };

    struct AddressInput {
        char text[1024]{};
        std::string query;
        std::string requested_query;
        std::string error;
        std::vector<AddressSuggestion> suggestions;
        std::optional<AddressSuggestion> selected;
        std::optional<AddressSuggestion> pending_selection;
        std::future<AddressSearchResult> pending;
        std::future<AddressSearchResult> localization;
        std::string localization_error;
        unsigned long selection_revision = 0;
        unsigned long localization_revision = 0;
        bool needs_localization = false;
        bool localizing() const {
            return selected && (needs_localization ||
                (localization.valid() && localization_revision == selection_revision));
        }
        std::chrono::steady_clock::time_point changed_at{};
        std::chrono::steady_clock::time_point requested_at{};
        bool open = false;
        bool popup_requested = false;
    };

    void applyTheme();
    bool loadFonts();

    void renderFrame();
    void renderBackground();
    void renderAuthScreen();
    void renderLoginForm();
    void renderRegistrationForm();
    void renderShell();
    void renderHeader();
    void renderSidebar();
    void renderContent();

    void renderPageHeader(const char* title, const char* subtitle);
    void renderAlert(const std::string& message, bool is_error);
    void renderOrdersPage();
    void renderOrderCard(const Order& order,
                         const std::vector<WarehouseItem>& items);
    void renderShipmentPage();
    void renderWarehousePage();
    void renderJournalPage();
    void renderEmptyState(const char* title, const char* hint);
    void navItem(const char* label, Page page);

    void renderAddressInput(const char* label, AddressInput& input, bool embedded_results = false);
    void attemptLogin();
    void logoutClient();
    void refreshOrdersCache(bool force = false);

    int width_;
    int height_;
    std::string title_;
    LogisticService& logistics_;
    IRepository& repo_;
    SimulationEngine* simulation_ = nullptr;
    ErrorDiagFn route_error_diag_;

    GLFWwindow* window_ = nullptr;
    bool initialized_ = false;

    ImFont* body_font_ = nullptr;
    ImFont* heading_font_ = nullptr;
    ImFont* title_font_ = nullptr;
    ImFont* small_font_ = nullptr;
    ImFont* mono_font_ = nullptr;

    char login_input_[64]{};
    char password_input_[256]{};
    char reg_login_[64]{};
    char reg_password_[256]{};
    char reg_password_confirmation_[256]{};
    int active_client_id_ = 0;
    std::string active_client_name_;
    std::string active_client_phone_;
    bool registration_mode_ = false;
    Page page_ = Page::Orders;
    std::string active_client_info_;

    char reg_name_[128]{};
    char reg_phone_[64]{};
    int reg_existing_client_id_ = 0;
    std::string reg_phone_error_;
    AddressInput reg_address_;
    AddressInput delivery_address_;
    bool use_account_address_ = true;
    DeliveryTariff selected_delivery_tariff_ = DeliveryTariff::Standard;
    std::array<DeliveryQuote, 3> delivery_quotes_{};
    double quoted_weight_kg_ = -1.0;
    double quoted_longitude_ = 0.0;
    double quoted_latitude_ = 0.0;
    std::chrono::steady_clock::time_point quotes_refreshed_at_{};
    std::string client_status_message_;
    bool client_status_is_error_ = false;

    double order_weight_kg_ = 0.0;
    char tracking_input_[128]{};
    std::vector<int> selected_item_ids_;
    std::string warehouse_message_;
    bool warehouse_message_is_error_ = false;
    struct WarehouseAsyncResult {
        int client_id = 0;
        std::string message;
        bool is_error = false;
        bool clear_input = false;
    };
    std::future<WarehouseAsyncResult> warehouse_task_;
    int cancel_order_id_input_ = 1;
    std::string order_status_message_;
    bool order_status_is_error_ = false;

    std::vector<Order> cached_orders_;
    int cached_orders_client_id_ = 0;
    std::chrono::steady_clock::time_point last_orders_refresh_{};
    std::unique_ptr<RouteMapView> route_map_;
    int map_order_id_ = 0;

    mutable std::mutex events_mutex_;
    std::vector<std::string> recent_events_;
};
