#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <optional>
#include <mutex>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "AddressSuggestions.h"
#include "Ship24Service.h"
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
             ErrorDiagFn route_error_diag = nullptr,
             Ship24Service* ship24 = nullptr);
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
        Tracking,
        Journal
    };

    struct Ship24Request {
        std::string tracking_number;
        int client_id = 0;
        int generation = 0;
        std::chrono::steady_clock::time_point started_at{};
        std::shared_ptr<std::atomic<bool>> done;
        std::shared_ptr<Ship24UpdateResult> result;
        std::thread worker;

        ~Ship24Request();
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
    void renderTrackingPage();
    void renderShip24Card(const Ship24StoredTracking& record);
    void renderJournalPage();
    void renderEmptyState(const char* title, const char* hint);
    void navItem(const char* label, Page page);

    void renderAddressInput(const char* label, AddressInput& input);
    void attemptLogin();
    void logoutClient();
    void refreshOrdersCache(bool force = false);

    void submitShip24Update(const std::string& tracking_number);
    void pollShip24Updates();
    void joinShip24Requests();
    void refreshShip24Cache();
    bool ship24RequestActive(const std::string& tracking_number) const;
    static std::string ship24RequestKey(int client_id,
                                        const std::string& tracking_number);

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

    int client_id_input_ = 1;
    int active_client_id_ = 0;
    std::string active_client_name_;
    std::string active_client_phone_;
    bool registration_mode_ = false;
    Page page_ = Page::Orders;
    std::string active_client_info_;

    char reg_name_[128]{};
    char reg_phone_[64]{};
    AddressInput reg_address_;
    AddressInput delivery_address_;
    bool use_account_address_ = true;
    std::string client_status_message_;
    bool client_status_is_error_ = false;

    double order_weight_kg_ = 0.0;
    char tracking_input_[128]{};
    std::vector<int> selected_item_ids_;
    std::string warehouse_message_;
    bool warehouse_message_is_error_ = false;
    int cancel_order_id_input_ = 1;
    std::string order_status_message_;
    bool order_status_is_error_ = false;

    std::vector<Order> cached_orders_;
    int cached_orders_client_id_ = 0;
    std::chrono::steady_clock::time_point last_orders_refresh_{};
    std::unique_ptr<RouteMapView> route_map_;
    int map_order_id_ = 0;

    Ship24Service* ship24_ = nullptr;
    char ship24_tracking_input_[128]{};
    std::string ship24_message_;
    bool ship24_message_is_error_ = false;
    std::vector<Ship24StoredTracking> cached_ship24_;
    int cached_ship24_client_id_ = 0;
    bool ship24_cache_dirty_ = true;
    std::unordered_map<std::string, std::unique_ptr<Ship24Request>>
        ship24_requests_;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point>
        ship24_last_request_;
    int ship24_generation_ = 0;

    mutable std::mutex events_mutex_;
    std::vector<std::string> recent_events_;
};
