#pragma once

#include <chrono>
#include <functional>
#include <future>
#include <optional>
#include <mutex>
#include <string>
#include <vector>

#include "AddressSuggestions.h"

class IRepository;
class LogisticService;
class SimulationEngine;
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
    };
    void renderAddressInput(const char* label, AddressInput& input);
    bool loadCyrillicFont();
    void refreshOrdersCache(bool force = false);
    void renderFrame();
    void renderClientSection();
    void renderOrderSection();
    void renderOrdersTableSection();
    void renderSimulationSection();
    void renderWarehouseSection();

    int width_;
    int height_;
    std::string title_;
    LogisticService& logistics_;
    IRepository& repo_;
    SimulationEngine* simulation_ = nullptr;
    ErrorDiagFn route_error_diag_;

    GLFWwindow* window_ = nullptr;
    bool initialized_ = false;

    int client_id_input_ = 1;
    int active_client_id_ = 0;
    bool registration_mode_ = false;
    int page_ = 0;
    std::string active_client_info_;

    char reg_name_[128]{};
    char reg_phone_[64]{};
    AddressInput reg_address_;
    AddressInput delivery_address_;
    bool use_account_address_ = true;
    std::string client_status_message_;
    bool client_status_is_error_ = false;

    double order_weight_kg_ = 1.0;
    char tracking_input_[128]{};
    std::vector<int> selected_item_ids_;
    std::string warehouse_message_;
    int cancel_order_id_input_ = 1;
    std::string order_status_message_;
    bool order_status_is_error_ = false;

    std::vector<std::string> cached_order_rows_;
    std::vector<int> cached_order_ids_;
    int cached_orders_client_id_ = 0;
    std::chrono::steady_clock::time_point last_orders_refresh_{};

    mutable std::mutex events_mutex_;
    std::vector<std::string> recent_events_;
};
