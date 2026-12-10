#include "ImGuiApp.h"

#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <openssl/crypto.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#if defined(__APPLE__)
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#endif

#include "LogisticService.h"
#include "RouteMapView.h"
#include "TrackingService.h"
#include "events.h"
#include "interface.h"
#include "models.h"

#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"

namespace {

constexpr ImU32 kBgTop = IM_COL32(9, 15, 28, 255);
constexpr ImU32 kBgBottom = IM_COL32(16, 27, 48, 255);
constexpr ImU32 kSurface = IM_COL32(19, 31, 53, 255);
constexpr ImU32 kSurfaceAlt = IM_COL32(25, 39, 65, 255);
constexpr ImU32 kFieldBg = IM_COL32(13, 23, 41, 255);
constexpr ImU32 kSurfaceHover = IM_COL32(33, 50, 82, 255);
constexpr ImU32 kBorder = IM_COL32(38, 54, 84, 255);
constexpr ImU32 kBorderSoft = IM_COL32(31, 45, 71, 255);
constexpr ImU32 kText = IM_COL32(230, 237, 247, 255);
constexpr ImU32 kMuted = IM_COL32(140, 160, 191, 255);
constexpr ImU32 kFaint = IM_COL32(96, 115, 145, 255);
constexpr ImU32 kAccent = IM_COL32(56, 189, 248, 255);
constexpr ImU32 kAccentHover = IM_COL32(125, 211, 252, 255);
constexpr ImU32 kAccentActive = IM_COL32(14, 165, 233, 255);
constexpr ImU32 kAccentSoft = IM_COL32(56, 189, 248, 34);
constexpr ImU32 kSuccess = IM_COL32(52, 211, 153, 255);
constexpr ImU32 kSuccessText = IM_COL32(110, 231, 183, 255);
constexpr ImU32 kSuccessSoft = IM_COL32(52, 211, 153, 34);
constexpr ImU32 kWarning = IM_COL32(251, 191, 36, 255);
constexpr ImU32 kWarningSoft = IM_COL32(251, 191, 36, 36);
constexpr ImU32 kDanger = IM_COL32(248, 113, 113, 255);
constexpr ImU32 kDangerText = IM_COL32(252, 165, 165, 255);
constexpr ImU32 kDangerSoft = IM_COL32(248, 113, 113, 36);
constexpr ImU32 kOnAccent = IM_COL32(6, 18, 32, 255);

ImVec4 colorOf(ImU32 color) {
    return ImGui::ColorConvertU32ToFloat4(color);
}

void pushFont(ImFont* font) {
    if (font != nullptr) ImGui::PushFont(font);
}

void popFont(ImFont* font) {
    if (font != nullptr) ImGui::PopFont();
}

bool accentButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f)) {
    ImGui::PushStyleColor(ImGuiCol_Button, colorOf(kAccent));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, colorOf(kAccentHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, colorOf(kAccentActive));
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kOnAccent));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

bool ghostButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f),
                 bool danger = false) {
    ImGui::PushStyleColor(ImGuiCol_Button, colorOf(kSurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          colorOf(danger ? kDangerSoft : kSurfaceHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          colorOf(danger ? kDangerSoft : kAccentSoft));
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(danger ? kDanger : kText));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

void fieldLabel(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
}

void badge(const char* text, ImU32 background, ImU32 foreground) {
    const ImVec2 text_size = ImGui::CalcTextSize(text);
    const ImVec2 position = ImGui::GetCursorScreenPos();
    const ImVec2 size(text_size.x + 20.0f, text_size.y + 8.0f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(position, ImVec2(position.x + size.x, position.y + size.y),
                        background, size.y * 0.5f);
    draw->AddText(ImVec2(position.x + 10.0f, position.y + 4.0f), foreground, text);
    ImGui::Dummy(size);
}

void softSeparator() {
    ImGui::Dummy(ImVec2(0.0f, 3.0f));
    const ImVec2 position = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::GetWindowDrawList()->AddRectFilled(
        position, ImVec2(position.x + width, position.y + 1.0f), kBorderSoft);
    ImGui::Dummy(ImVec2(0.0f, 5.0f));
}

void accentProgress(float fraction, float height, ImU32 fill,
                    const char* overlay = nullptr) {
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, colorOf(fill));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, colorOf(kFieldBg));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, height * 0.5f);
    ImGui::ProgressBar(std::clamp(fraction, 0.0f, 1.0f),
                       ImVec2(-FLT_MIN, height), overlay ? overlay : "");
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

void drawLogo(ImDrawList* draw, const ImVec2& position, float size, ImFont* font) {
    draw->AddRectFilled(position, ImVec2(position.x + size, position.y + size),
                        kAccent, size * 0.28f);
    draw->AddRect(position, ImVec2(position.x + size, position.y + size),
                  IM_COL32(255, 255, 255, 40), size * 0.28f, 0, 1.5f);
    if (font != nullptr) {
        const char* mark = "A";
        const float font_size = size * 0.5f;
        const ImVec2 text_size =
            font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, mark);
        draw->AddText(font, font_size,
                      ImVec2(position.x + (size - text_size.x) * 0.5f,
                             position.y + (size - text_size.y) * 0.5f),
                      kOnAccent, mark);
    }
}

const char* shortTransport(Transport transport) {
    return transport == Transport::Truck ? "Грузовой" : "Легковой";
}

const char* tariffLabel(DeliveryTariff tariff) {
    switch (tariff) {
        case DeliveryTariff::Economy: return "Эконом";
        case DeliveryTariff::Express: return "Экспресс";
        case DeliveryTariff::Standard: return "Стандарт";
    }
    return "Стандарт";
}

const char* tariffDescription(DeliveryTariff tariff) {
    switch (tariff) {
        case DeliveryTariff::Economy: return "дешевле, дольше";
        case DeliveryTariff::Express: return "приоритетная доставка";
        case DeliveryTariff::Standard: return "баланс цены и срока";
    }
    return "баланс цены и срока";
}

std::string formatMoney(double amount) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", amount);
    return buffer;
}

struct StatusVisual {
    const char* label;
    ImU32 foreground;
    ImU32 background;
};

StatusVisual statusVisual(OrderStatus status) {
    switch (status) {
    case OrderStatus::Created:
        return {"Создана", kMuted, IM_COL32(140, 160, 191, 32)};
    case OrderStatus::Assigned:
        return {"Курьер назначен", kAccent, kAccentSoft};
    case OrderStatus::InTransit:
        return {"В пути", kWarning, kWarningSoft};
    case OrderStatus::Delivered:
        return {"Доставлена", kSuccess, kSuccessSoft};
    case OrderStatus::Cancelled:
        return {"Отменена", kDanger, kDangerSoft};
    }
    return {"Неизвестно", kMuted, IM_COL32(140, 160, 191, 32)};
}

std::string formatArrival(std::time_t timestamp) {
    const std::tm* local = std::localtime(&timestamp);
    char buffer[64]{};
    if (local) std::strftime(buffer, sizeof(buffer), "%d.%m.%Y %H:%M:%S", local);
    return buffer;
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

void drawBackdrop(ImDrawList* draw, const ImVec2& position, const ImVec2& size) {
    draw->AddRectFilledMultiColor(
        position, ImVec2(position.x + size.x, position.y + size.y),
        kBgTop, kBgTop, kBgBottom, kBgBottom);
    draw->AddCircleFilled(
        ImVec2(position.x + size.x * 0.92f, position.y - size.y * 0.08f),
        size.x * 0.33f, IM_COL32(56, 189, 248, 15));
    draw->AddCircleFilled(
        ImVec2(position.x - size.x * 0.02f, position.y + size.y * 1.05f),
        size.x * 0.28f, IM_COL32(45, 212, 191, 12));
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

    glfwSetErrorCallback([](int error, const char* description) {
        std::cerr << "GLFW ошибка (" << error << "): "
                  << (description ? description : "неизвестно") << '\n';
    });
#if defined(__linux__) && defined(GLFW_PLATFORM)
    if (std::getenv("SNAP") != nullptr && std::getenv("DISPLAY") != nullptr) {
        glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
    }
#endif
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

    glfwSetWindowSizeLimits(window_, 1080, 700, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(window_);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    applyTheme();

    if (!loadFonts()) {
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

void ImGuiApp::applyTheme() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowPadding = ImVec2(20.0f, 18.0f);
    style.FramePadding = ImVec2(12.0f, 8.0f);
    style.CellPadding = ImVec2(10.0f, 9.0f);
    style.ItemSpacing = ImVec2(10.0f, 8.0f);
    style.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
    style.IndentSpacing = 18.0f;
    style.ScrollbarSize = 12.0f;
    style.GrabMinSize = 10.0f;

    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.TabBorderSize = 0.0f;
    style.TabBarBorderSize = 0.0f;

    style.WindowRounding = 16.0f;
    style.ChildRounding = 12.0f;
    style.FrameRounding = 8.0f;
    style.PopupRounding = 12.0f;
    style.ScrollbarRounding = 12.0f;
    style.GrabRounding = 8.0f;
    style.TabRounding = 8.0f;

    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.ButtonTextAlign = ImVec2(0.5f, 0.5f);
    style.SelectableTextAlign = ImVec2(0.0f, 0.5f);
    style.SeparatorTextBorderSize = 1.0f;
    style.SeparatorTextAlign = ImVec2(0.0f, 0.5f);
    style.SeparatorTextPadding = ImVec2(0.0f, 10.0f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = colorOf(kText);
    colors[ImGuiCol_TextDisabled] = colorOf(kMuted);
    colors[ImGuiCol_WindowBg] = colorOf(kSurface);
    colors[ImGuiCol_ChildBg] = colorOf(kSurface);
    colors[ImGuiCol_PopupBg] = colorOf(kSurfaceAlt);
    colors[ImGuiCol_Border] = colorOf(kBorder);
    colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_FrameBg] = colorOf(kFieldBg);
    colors[ImGuiCol_FrameBgHovered] = colorOf(kSurfaceHover);
    colors[ImGuiCol_FrameBgActive] = colorOf(kSurfaceHover);
    colors[ImGuiCol_TitleBg] = colorOf(kSurface);
    colors[ImGuiCol_TitleBgActive] = colorOf(kSurface);
    colors[ImGuiCol_TitleBgCollapsed] = colorOf(kSurface);
    colors[ImGuiCol_MenuBarBg] = colorOf(kSurface);
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_ScrollbarGrab] = colorOf(IM_COL32(52, 70, 104, 190));
    colors[ImGuiCol_ScrollbarGrabHovered] = colorOf(IM_COL32(72, 95, 135, 220));
    colors[ImGuiCol_ScrollbarGrabActive] = colorOf(kAccent);
    colors[ImGuiCol_CheckMark] = colorOf(kAccent);
    colors[ImGuiCol_SliderGrab] = colorOf(kAccent);
    colors[ImGuiCol_SliderGrabActive] = colorOf(kAccentHover);
    colors[ImGuiCol_Button] = colorOf(kSurfaceAlt);
    colors[ImGuiCol_ButtonHovered] = colorOf(kSurfaceHover);
    colors[ImGuiCol_ButtonActive] = colorOf(kAccentSoft);
    colors[ImGuiCol_Header] = colorOf(kAccentSoft);
    colors[ImGuiCol_HeaderHovered] = colorOf(IM_COL32(56, 189, 248, 52));
    colors[ImGuiCol_HeaderActive] = colorOf(IM_COL32(56, 189, 248, 70));
    colors[ImGuiCol_Separator] = colorOf(kBorder);
    colors[ImGuiCol_SeparatorHovered] = colorOf(kAccent);
    colors[ImGuiCol_SeparatorActive] = colorOf(kAccent);
    colors[ImGuiCol_ResizeGrip] = colorOf(kBorder);
    colors[ImGuiCol_ResizeGripHovered] = colorOf(kAccent);
    colors[ImGuiCol_ResizeGripActive] = colorOf(kAccent);
    colors[ImGuiCol_Tab] = colorOf(kSurfaceAlt);
    colors[ImGuiCol_TabHovered] = colorOf(kAccentSoft);
    colors[ImGuiCol_TabSelected] = colorOf(kSurfaceHover);
    colors[ImGuiCol_PlotLines] = colorOf(kAccent);
    colors[ImGuiCol_PlotLinesHovered] = colorOf(kAccentHover);
    colors[ImGuiCol_PlotHistogram] = colorOf(kAccent);
    colors[ImGuiCol_PlotHistogramHovered] = colorOf(kAccentHover);
    colors[ImGuiCol_TableHeaderBg] = colorOf(kSurfaceAlt);
    colors[ImGuiCol_TableBorderStrong] = colorOf(kBorder);
    colors[ImGuiCol_TableBorderLight] = colorOf(kBorderSoft);
    colors[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_TableRowBgAlt] = colorOf(IM_COL32(255, 255, 255, 9));
    colors[ImGuiCol_TextSelectedBg] = colorOf(kAccentSoft);
    colors[ImGuiCol_DragDropTarget] = colorOf(kAccent);
    colors[ImGuiCol_NavCursor] = colorOf(kAccent);
    colors[ImGuiCol_NavWindowingHighlight] = colorOf(kAccent);
    colors[ImGuiCol_NavWindowingDimBg] = ImVec4(0.02f, 0.04f, 0.08f, 0.55f);
    colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.04f, 0.08f, 0.65f);
}

bool ImGuiApp::loadFonts() {
    namespace fs = std::filesystem;
    ImGuiIO& io = ImGui::GetIO();

    const auto findFont = [](std::initializer_list<const char*> candidates) {
        for (const char* path : candidates) {
            if (path != nullptr && fs::exists(path)) return std::string(path);
        }
        return std::string();
    };

    const std::string regular = findFont({
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf"
    });
    if (regular.empty()) {
        return false;
    }

    std::string bold = findFont({
        "C:/Windows/Fonts/segoeuib.ttf",
        "C:/Windows/Fonts/arialbd.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf"
    });
    if (bold.empty()) bold = regular;

    std::string mono = findFont({
        "C:/Windows/Fonts/consola.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/System/Library/Fonts/Supplemental/Courier New.ttf"
    });
    if (mono.empty()) mono = regular;

    // Cyrillic по умолчанию не включает ł, ĺ, ś и другие буквы местных
    // названий. Без этих диапазонов ImGui рисует вместо них символ '?'.
    static const ImWchar ranges[] = {
        0x0020, 0x024F, // Латиница, Latin Extended-A/B
        0x0300, 0x052F, // Диакритика, греческий и кириллица
        0x1E00, 0x1EFF, // Latin Extended Additional
        0x2000, 0x206F, // Пунктуация (включая длинное тире)
        0x20A0, 0x20CF, // Валюты
        0x2116, 0x2116, // №
        0x2DE0, 0x2DFF, // Cyrillic Extended-A
        0xA640, 0xA69F, // Cyrillic Extended-B
        0
    };
    const auto addFont = [&](const std::string& path, float size, ImFont** out) {
        ImFontConfig config;
        config.OversampleH = 2;
        config.OversampleV = 1;
        config.PixelSnapH = true;
        *out = io.Fonts->AddFontFromFileTTF(path.c_str(), size, &config, ranges);
        return *out != nullptr;
    };

    if (!addFont(regular, 17.0f, &body_font_)) {
        return false;
    }
    if (!addFont(bold, 21.0f, &heading_font_)) heading_font_ = body_font_;
    if (!addFont(bold, 28.0f, &title_font_)) title_font_ = heading_font_;
    if (!addFont(regular, 14.0f, &small_font_)) small_font_ = body_font_;
    if (!addFont(mono, 15.0f, &mono_font_)) mono_font_ = body_font_;

    io.FontDefault = body_font_;
    return true;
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
        cached_orders_.clear();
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

    cached_orders_ = repo_.getOrdersByClient(active_client_id_);
    cached_orders_client_id_ = active_client_id_;
    last_orders_refresh_ = now;
}

void ImGuiApp::attemptLogin() {
    Client client;
    bool authenticated = false;
    try {
        authenticated = logistics_.authenticate(login_input_, password_input_, client);
    } catch (const std::exception&) {
        OPENSSL_cleanse(password_input_, sizeof(password_input_));
        client_status_message_ = "Не удалось выполнить вход. Попробуйте ещё раз.";
        client_status_is_error_ = true;
        return;
    }
    OPENSSL_cleanse(password_input_, sizeof(password_input_));
    if (authenticated) {
        active_client_id_ = client.Get_id();
        active_client_name_ = client.Get_name();
        active_client_phone_ = client.Get_phone();
        active_client_info_ = formatClientInfo(client);
        page_ = Page::Orders;
        client_status_message_ = "Клиент найден. Добро пожаловать!";
        client_status_is_error_ = false;
        refreshOrdersCache(true);
    } else {
        active_client_id_ = 0;
        active_client_name_.clear();
        active_client_phone_.clear();
        active_client_info_.clear();
        client_status_message_ =
            "Неверный логин или пароль.";
        client_status_is_error_ = true;
        refreshOrdersCache(true);
    }
}

void ImGuiApp::logoutClient() {
    active_client_id_ = 0;
    active_client_name_.clear();
    active_client_phone_.clear();
    active_client_info_.clear();
    client_status_message_.clear();
    order_status_message_.clear();
    login_input_[0] = '\0';
    OPENSSL_cleanse(password_input_, sizeof(password_input_));
    OPENSSL_cleanse(reg_password_, sizeof(reg_password_));
    OPENSSL_cleanse(reg_password_confirmation_, sizeof(reg_password_confirmation_));
    cancel_order_id_input_ = 0;
    order_weight_kg_ = 0.0;
    selected_item_ids_.clear();
    warehouse_message_.clear();
    warehouse_message_is_error_ = false;
    tracking_input_[0] = '\0';
    use_account_address_ = true;
    selected_delivery_tariff_ = DeliveryTariff::Standard;
    delivery_address_.text[0] = '\0';
    delivery_address_.query.clear();
    delivery_address_.selected.reset();
    delivery_address_.pending_selection.reset();
    delivery_address_.suggestions.clear();
    ++delivery_address_.selection_revision;
    delivery_address_.needs_localization = false;
    delivery_address_.localization_error.clear();
    ++reg_address_.selection_revision;
    reg_address_.needs_localization = false;
    reg_address_.localization_error.clear();
    if (!delivery_address_.pending.valid()) delivery_address_.requested_query.clear();
    delivery_address_.open = false;
    delivery_address_.popup_requested = false;
    page_ = Page::Orders;
    refreshOrdersCache(true);
}

void ImGuiApp::renderAddressInput(const char* label, AddressInput& input, bool embedded_results) {
    ImGui::PushID(label);
    fieldLabel(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool edited = ImGui::InputText("##address", input.text, sizeof(input.text));
    const ImVec2 field_min = ImGui::GetItemRectMin();
    const ImVec2 field_max = ImGui::GetItemRectMax();
    if (ImGui::IsItemActivated()) input.open = true;
    // InputText может вернуть старый текст в кадре потери фокуса. Применяем выбор
    // после обработки этого состояния, чтобы он не перезаписал выбранный адрес.
    const bool applying_selection = input.pending_selection.has_value();
    if (applying_selection) {
        input.selected = std::move(input.pending_selection);
        input.pending_selection.reset();
        ++input.selection_revision;
        input.needs_localization = input.selected->osm_id > 0 && !input.selected->osm_type.empty();
        input.localization_error.clear();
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
        ++input.selection_revision;
        input.needs_localization = false;
        input.localization_error.clear();
        input.error.clear();
        if (!input.pending.valid()) input.requested_query.clear();
        input.open = true;
        input.suggestions.erase(std::remove_if(input.suggestions.begin(), input.suggestions.end(),
            [&](const AddressSuggestion& item) {
                return !AddressSuggestions::matches(text, item.label + " " + item.detail);
            }),
            input.suggestions.end());
    }

    if (input.pending.valid() &&
        input.pending.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try {
            auto result = input.pending.get();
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

    if (input.localization.valid() &&
        input.localization.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        AddressSearchResult result;
        try { result = input.localization.get(); }
        catch (const std::exception&) {
            result.error = "Не удалось получить русское название. Оставлен исходный адрес.";
        }
        // Результат старого выбора не должен перезаписать ручное редактирование
        // или более поздний выбор (в том числе с той же подписью).
        if (input.selected && input.localization_revision == input.selection_revision) {
            if (!result.addresses.empty() && result.addresses.front().label.size() < sizeof(input.text)) {
                input.selected = std::move(result.addresses.front());
                std::snprintf(input.text, sizeof(input.text), "%s", input.selected->label.c_str());
                input.query = input.selected->label;
            } else {
                input.localization_error = result.error.empty()
                    ? "Русское название недоступно. Оставлен исходный адрес." : result.error;
            }
        }
    }
    if (input.needs_localization && input.selected && !input.localization.valid()) {
        input.needs_localization = false;
        input.localization_revision = input.selection_revision;
        input.localization = std::async(std::launch::async,
            [source = *input.selected] { return AddressSuggestions::localizeRussian(source); });
    }
    if (input.localizing()) {
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
        ImGui::TextWrapped("Получаем адрес на русском языке...");
        ImGui::PopStyleColor();
    } else if (!input.localization_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
        ImGui::TextWrapped("%s", input.localization_error.c_str());
        ImGui::PopStyleColor();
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

    bool desired_popup = input.open && !input.selected && characters >= 3;
    const std::string popup_name = std::string("##AddressResults_") + label;

    if (desired_popup && !embedded_results) {
        if (!input.popup_requested) {
            ImGui::OpenPopup(popup_name.c_str());
            input.popup_requested = true;
        } else if (!ImGui::IsPopupOpen(popup_name.c_str())) {
            // Попап был закрыт ImGui (клик снаружи или Escape).
            input.open = false;
            input.popup_requested = false;
            desired_popup = false;
        }
    }

    // Постоянная строка подсказки не меняет высоту формы при открытии списка.
    ImGui::TextColored(colorOf(kFaint), "Город, улица, дом — минимум 3 символа");

    if ((embedded_results && desired_popup) || (!embedded_results && input.popup_requested)) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float popup_width = std::min(std::max(field_max.x - field_min.x, 120.0f),
                                           viewport->WorkSize.x - 16.0f);
        const float inner_width = std::max(popup_width - 16.0f - style.ScrollbarSize, 40.0f);
        float content_height = 16.0f;
        if (!input.error.empty()) {
            content_height += ImGui::CalcTextSize(input.error.c_str(), nullptr, false,
                                                  inner_width).y;
        } else if (input.pending.valid() || input.requested_query != input.query) {
            content_height += ImGui::GetTextLineHeight();
        } else if (input.suggestions.empty()) {
            content_height += ImGui::CalcTextSize(
                "Адреса не найдены. Уточните город, улицу и номер дома.",
                nullptr, false, inner_width).y;
        }
        for (const AddressSuggestion& suggestion : input.suggestions) {
            content_height += ImGui::CalcTextSize(suggestion.label.c_str(), nullptr,
                                                  false, inner_width).y +
                              style.ItemSpacing.y;
            if (!suggestion.detail.empty())
                content_height += 2.0f + ImGui::CalcTextSize(suggestion.detail.c_str(), nullptr,
                                                      false, inner_width).y;
        }
        const float below = std::max(0.0f, viewport->WorkPos.y + viewport->WorkSize.y - field_max.y - 12.0f);
        const float above = std::max(0.0f, field_min.y - viewport->WorkPos.y - 12.0f);
        const bool open_above = below < std::min(content_height, 240.0f) && above > below;
        const float popup_height = std::max(1.0f,
            std::min({content_height, 240.0f, open_above ? above : below}));
        const float popup_y = open_above ? field_min.y - popup_height - 4.0f : field_max.y + 4.0f;
        const float popup_x = std::clamp(field_min.x, viewport->WorkPos.x + 8.0f,
            viewport->WorkPos.x + viewport->WorkSize.x - popup_width - 8.0f);
        if (!embedded_results) {
            ImGui::SetNextWindowPos(ImVec2(popup_x, popup_y), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(popup_width, popup_height), ImGuiCond_Always);
        }

        ImGui::PushStyleColor(embedded_results ? ImGuiCol_ChildBg : ImGuiCol_PopupBg,
                             colorOf(IM_COL32(11, 19, 34, 255)));
        ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorder));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
        ImGui::PushStyleVar(embedded_results ? ImGuiStyleVar_ChildRounding : ImGuiStyleVar_PopupRounding,
                            12.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

        // В регистрации список является частью формы, а не отдельным окном:
        // он не перекрывает поля и обрезается только своей областью прокрутки.
        const float embedded_height = std::min(content_height,
            std::min(180.0f, std::max(40.0f, viewport->WorkSize.y * 0.25f)));
        const bool results_visible = embedded_results
            ? ImGui::BeginChild(popup_name.c_str(), ImVec2(0.0f, embedded_height),
                                ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding)
            : ImGui::BeginPopup(popup_name.c_str(),
                                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        if (results_visible) {
            if (!desired_popup) {
                if (!embedded_results) ImGui::CloseCurrentPopup();
            } else {
                if (!input.error.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kDanger));
                    ImGui::TextWrapped("%s", input.error.c_str());
                    ImGui::PopStyleColor();
                    if (ImGui::SmallButton("Повторить поиск")) input.requested_query.clear();
                } else if (input.pending.valid() || input.requested_query != input.query) {
                    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
                    ImGui::TextUnformatted("Поиск адресов...");
                    ImGui::PopStyleColor();
                } else if (input.suggestions.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
                    ImGui::TextWrapped("Адреса не найдены. Уточните город, улицу и номер дома.");
                    ImGui::PopStyleColor();
                }
                for (std::size_t i = 0; i < input.suggestions.size(); ++i) {
                    const auto& suggestion = input.suggestions[i];
                    ImGui::PushID(static_cast<int>(i));
                    const bool fits = suggestion.label.size() < sizeof(input.text);
                    ImGui::BeginDisabled(!fits);
                    const float wrap_width = ImGui::GetContentRegionAvail().x;
                    float height = ImGui::CalcTextSize(
                        suggestion.label.c_str(), nullptr, false, wrap_width).y;
                    if (!suggestion.detail.empty())
                        height += 2.0f + ImGui::CalcTextSize(
                            suggestion.detail.c_str(), nullptr, false, wrap_width).y;
                    const ImVec2 position = ImGui::GetCursorPos();
                    const bool chosen =
                        ImGui::Selectable("##address", false, 0, ImVec2(0.0f, height));
                    const ImVec2 next_position = ImGui::GetCursorPos();
                    ImGui::SetCursorPos(position);
                    ImGui::TextWrapped("%s", suggestion.label.c_str());
                    if (!suggestion.detail.empty()) {
                        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + 2.0f);
                        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
                        ImGui::TextWrapped("%s", suggestion.detail.c_str());
                        ImGui::PopStyleColor();
                    }
                    ImGui::SetCursorPos(next_position);
                    ImGui::EndDisabled();
                    ImGui::PopID();
                    if (chosen) {
                        input.pending_selection = suggestion;
                        input.open = false;
                        desired_popup = false;
                        if (!embedded_results) ImGui::CloseCurrentPopup();
                        break;
                    }
                }
            }
            if (!embedded_results) ImGui::EndPopup();
        }
        // BeginChild требует EndChild даже при невидимом содержимом.
        if (embedded_results) ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
        if (!desired_popup) input.popup_requested = false;
    }

    ImGui::PopID();
}

void ImGuiApp::renderBackground() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, colorOf(kBgTop));

    ImGui::Begin("##Background", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoNavFocus);
    drawBackdrop(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(),
                 ImGui::GetWindowSize());
    ImGui::End();

    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void ImGuiApp::renderAuthScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(520.0f, 0.0f),
        ImVec2(520.0f, viewport->WorkSize.y - 48.0f));
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
               viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));

    ImGui::PushStyleColor(ImGuiCol_WindowBg, colorOf(kSurface));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorder));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 20.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(34.0f, 30.0f));

    ImGui::Begin("##AuthWindow", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 logo_position = ImGui::GetCursorScreenPos();
    drawLogo(draw, logo_position, 52.0f, heading_font_);
    ImGui::Dummy(ImVec2(52.0f, 52.0f));
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    pushFont(title_font_);
    ImGui::TextUnformatted("Anchor Logistic");
    popFont(title_font_);
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextUnformatted("карго-доставка без лишних забот");
    ImGui::PopStyleColor();
    ImGui::EndGroup();

    softSeparator();

    if (registration_mode_) {
        renderRegistrationForm();
    } else {
        renderLoginForm();
    }

    renderAlert(client_status_message_, client_status_is_error_);

    ImGui::End();

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void ImGuiApp::renderLoginForm() {
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kAccent));
    pushFont(small_font_);
    ImGui::TextUnformatted("ВХОД В ЛИЧНЫЙ КАБИНЕТ");
    popFont(small_font_);
    ImGui::PopStyleColor();

    fieldLabel("Логин");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##Login", login_input_, sizeof(login_input_));
    fieldLabel("Пароль");
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool submit = ImGui::InputText("##Password", password_input_, sizeof(password_input_),
        ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));

    if (accentButton("Войти в кабинет", ImVec2(-FLT_MIN, 44.0f)) || submit) {
        attemptLogin();
    }
    if (ghostButton("У меня нет аккаунта", ImVec2(-FLT_MIN, 40.0f))) {
        registration_mode_ = true;
        OPENSSL_cleanse(password_input_, sizeof(password_input_));
        client_status_message_.clear();
        client_status_is_error_ = false;
    }

}

void ImGuiApp::renderRegistrationForm() {
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kAccent));
    pushFont(small_font_);
    ImGui::TextUnformatted("РЕГИСТРАЦИЯ");
    popFont(small_font_);
    ImGui::PopStyleColor();

    fieldLabel("Имя и фамилия");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##RegName", reg_name_, sizeof(reg_name_));

    fieldLabel("Телефон");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText("##RegPhone", reg_phone_, sizeof(reg_phone_))) {
        reg_existing_client_id_ = 0;
        reg_phone_error_.clear();
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        try {
            Client existing;
            reg_existing_client_id_ = logistics_.findClientByPhone(reg_phone_, existing)
                ? existing.Get_id() : 0;
        } catch (const std::exception& e) {
            reg_phone_error_ = e.what();
        }
    }
    if (!reg_phone_error_.empty()) renderAlert(reg_phone_error_, true);
    if (reg_existing_client_id_ > 0) {
        renderAlert("Этот телефон уже зарегистрирован. Ваш ID: " +
                    std::to_string(reg_existing_client_id_), false);
        if (accentButton("Перейти ко входу", ImVec2(-FLT_MIN, 44.0f))) {
            registration_mode_ = false;
            client_status_message_ = "Аккаунт найден. Войдите по логину и паролю.";
            client_status_is_error_ = false;
        }
        if (ghostButton("Назад ко входу", ImVec2(-FLT_MIN, 40.0f))) {
            registration_mode_ = false;
            client_status_message_.clear();
        }
        return;
    }

    renderAddressInput("Адрес проживания", reg_address_, true);

    fieldLabel("Логин (3–32: латиница, цифры, . - _)");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##RegLogin", reg_login_, sizeof(reg_login_));
    fieldLabel("Пароль (8–128 байт)");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##RegPassword", reg_password_, sizeof(reg_password_), ImGuiInputTextFlags_Password);
    fieldLabel("Повторите пароль");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##RegPasswordConfirmation", reg_password_confirmation_,
        sizeof(reg_password_confirmation_), ImGuiInputTextFlags_Password);

    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    ImGui::BeginDisabled(reg_address_.localizing() || reg_address_.pending_selection.has_value());
    if (accentButton("Зарегистрироваться", ImVec2(-FLT_MIN, 44.0f))) {
        try {
            if (std::string(reg_password_) != reg_password_confirmation_)
                throw std::invalid_argument("Пароли не совпадают");
            const int new_id = logistics_.registerAccount(
                reg_name_, reg_phone_, reg_address_.text, reg_login_, reg_password_,
                reg_address_.selected ? &reg_address_.selected->coordinates : nullptr);
            std::snprintf(login_input_, sizeof(login_input_), "%s", reg_login_);
            reg_login_[0] = '\0';
            active_client_id_ = 0;
            active_client_name_.clear();
            active_client_phone_.clear();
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
            ++reg_address_.selection_revision;
            reg_address_.needs_localization = false;
            reg_address_.localization_error.clear();
            reg_address_.pending_selection.reset();
            reg_address_.open = false;
            reg_address_.popup_requested = false;
            client_status_message_ =
                "Ваш ID: " + std::to_string(new_id) +
                ". Аккаунт создан. Для входа введите свой пароль.";
            client_status_is_error_ = false;
            refreshOrdersCache(true);
        } catch (const std::invalid_argument& e) {
            client_status_message_ = std::string("Ошибка ввода: ") + e.what();
            client_status_is_error_ = true;
        } catch (const std::runtime_error& e) {
            client_status_message_ = std::string("Ошибка регистрации: ") + e.what();
            client_status_is_error_ = true;
        }
        OPENSSL_cleanse(reg_password_, sizeof(reg_password_));
        OPENSSL_cleanse(reg_password_confirmation_, sizeof(reg_password_confirmation_));
    }
    ImGui::EndDisabled();
    if (ghostButton("Назад ко входу", ImVec2(-FLT_MIN, 40.0f))) {
        registration_mode_ = false;
        OPENSSL_cleanse(reg_password_, sizeof(reg_password_));
        OPENSSL_cleanse(reg_password_confirmation_, sizeof(reg_password_confirmation_));
        client_status_message_.clear();
        client_status_is_error_ = false;
    }
}

void ImGuiApp::renderShell() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 20.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);

    ImGui::Begin("##Shell", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                     ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoNavFocus);

    drawBackdrop(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(),
                 ImGui::GetWindowSize());

    renderHeader();
    ImGui::Dummy(ImVec2(0.0f, 8.0f));

    renderSidebar();
    ImGui::SameLine(0.0f, 16.0f);
    renderContent();

    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void ImGuiApp::renderHeader() {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurface));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorder));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 14.0f));
    ImGui::BeginChild("##HeaderBar", ImVec2(0.0f, 84.0f), true);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0.0f, 0.0f));

    if (ImGui::BeginTable("##HeaderTable", 3, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("##Brand", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##Client", ImGuiTableColumnFlags_WidthFixed, 310.0f);
        ImGui::TableSetupColumn("##Logout", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableNextRow();

        if (ImGui::TableSetColumnIndex(0)) {
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 logo_position = ImGui::GetCursorScreenPos();
            drawLogo(draw, logo_position, 46.0f, heading_font_);
            ImGui::Dummy(ImVec2(46.0f, 46.0f));
            ImGui::SameLine(0.0f, 14.0f);
            ImGui::BeginGroup();
            ImGui::Dummy(ImVec2(0.0f, 3.0f));
            pushFont(heading_font_);
            ImGui::TextUnformatted("ANCHOR LOGISTIC");
            popFont(heading_font_);
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
            ImGui::TextUnformatted("международная карго-доставка");
            ImGui::PopStyleColor();
            ImGui::EndGroup();
        }

        if (ImGui::TableSetColumnIndex(1)) {
            const ImVec2 position = ImGui::GetCursorScreenPos();
            const ImVec2 size(ImGui::GetContentRegionAvail().x, 48.0f);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(position,
                                ImVec2(position.x + size.x, position.y + size.y),
                                kSurfaceAlt, 12.0f);
            draw->AddRect(position, ImVec2(position.x + size.x, position.y + size.y),
                          kBorder, 12.0f, 0, 1.0f);

            const std::string title = active_client_name_.empty()
                ? "Клиент #" + std::to_string(active_client_id_)
                : active_client_name_;
            const std::string subtitle = active_client_phone_.empty()
                ? "ID " + std::to_string(active_client_id_)
                : "ID " + std::to_string(active_client_id_) + " | " + active_client_phone_;

            if (body_font_ != nullptr) {
                draw->AddText(body_font_, body_font_->FontSize,
                              ImVec2(position.x + 14.0f, position.y + 6.0f), kText,
                              title.c_str());
            }
            if (small_font_ != nullptr) {
                draw->AddText(small_font_, small_font_->FontSize,
                              ImVec2(position.x + 14.0f, position.y + 27.0f), kMuted,
                              subtitle.c_str());
            }
            ImGui::Dummy(size);
        }

        if (ImGui::TableSetColumnIndex(2)) {
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 5.0f);
            if (ghostButton("Выйти", ImVec2(ImGui::GetContentRegionAvail().x, 38.0f))) {
                logoutClient();
            }
        }

        ImGui::EndTable();
    }

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

void ImGuiApp::navItem(const char* label, Page page) {
    const bool selected = page_ == page;
    const ImVec2 position = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, 42.0f);
    ImGui::InvisibleButton(label, size);
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) page_ = page;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (selected) {
        draw->AddRectFilled(position,
                            ImVec2(position.x + size.x, position.y + size.y),
                            kAccentSoft, 10.0f);
        draw->AddRectFilled(ImVec2(position.x, position.y + 10.0f),
                            ImVec2(position.x + 3.0f, position.y + size.y - 10.0f),
                            kAccent, 2.0f);
    } else if (hovered) {
        draw->AddRectFilled(position,
                            ImVec2(position.x + size.x, position.y + size.y),
                            kSurfaceHover, 10.0f);
    }

    const ImU32 color = selected ? kAccent : (hovered ? kText : kMuted);
    const ImVec2 text_size = ImGui::CalcTextSize(label);
    draw->AddText(ImVec2(position.x + 16.0f,
                         position.y + (size.y - text_size.y) * 0.5f),
                  color, label);
}

void ImGuiApp::renderSidebar() {
    float body_height = ImGui::GetContentRegionAvail().y;
    if (body_height <= 0.0f) body_height = 1.0f;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurface));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorder));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 16.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 6.0f));
    ImGui::BeginChild("##SidebarPanel", ImVec2(248.0f, body_height), true);

    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kFaint));
    pushFont(small_font_);
    ImGui::TextUnformatted("НАВИГАЦИЯ");
    popFont(small_font_);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, 2.0f));

    navItem("Где посылка", Page::Orders);
    navItem("Отправить посылку", Page::Shipment);
    navItem("Мой склад", Page::Warehouse);
    navItem("Журнал", Page::Journal);

    if (simulation_ != nullptr) {
        const float footer_y = ImGui::GetWindowHeight() - 112.0f;
        if (ImGui::GetCursorPosY() < footer_y) ImGui::SetCursorPosY(footer_y);
        softSeparator();

        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kFaint));
        pushFont(small_font_);
        ImGui::TextUnformatted("ДОСТАВКА");
        popFont(small_font_);
        ImGui::PopStyleColor();

        const bool running = simulation_->running();
        const ImVec2 dot_position = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(
            ImVec2(dot_position.x + 5.0f, dot_position.y + 8.0f), 4.0f,
            running ? kSuccess : kMuted);
        ImGui::Dummy(ImVec2(14.0f, 16.0f));
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(running ? kSuccess : kMuted));
        ImGui::TextUnformatted(running ? "Активна" : "Остановлена");
        ImGui::PopStyleColor();
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kFaint));
        ImGui::TextWrapped("Движок работает в фоне");
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void ImGuiApp::renderContent() {
    float body_height = ImGui::GetContentRegionAvail().y;
    if (body_height <= 0.0f) body_height = 1.0f;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurface));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorder));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 20.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 9.0f));
    ImGui::BeginChild("##ContentPanel", ImVec2(0.0f, body_height), true);

    switch (page_) {
    case Page::Orders:
        renderOrdersPage();
        break;
    case Page::Shipment:
        renderShipmentPage();
        break;
    case Page::Warehouse:
        renderWarehousePage();
        break;
    case Page::Journal:
        renderJournalPage();
        break;
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void ImGuiApp::renderPageHeader(const char* title, const char* subtitle) {
    pushFont(title_font_);
    ImGui::TextUnformatted(title);
    popFont(title_font_);
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextWrapped("%s", subtitle);
    ImGui::PopStyleColor();
    softSeparator();
}

void ImGuiApp::renderAlert(const std::string& message, bool is_error) {
    if (message.empty()) return;

    const ImU32 stripe = is_error ? kDanger : kSuccess;
    const ImU32 background = is_error ? IM_COL32(248, 113, 113, 22)
                                      : IM_COL32(52, 211, 153, 22);
    const ImU32 text_color = is_error ? kDangerText : kSuccessText;

    const ImVec2 position = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float wrap_width = width - 34.0f;
    const ImVec2 text_size =
        ImGui::CalcTextSize(message.c_str(), nullptr, false, wrap_width);
    const float height = text_size.y + 22.0f;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(position, ImVec2(position.x + width, position.y + height),
                        background, 10.0f);
    draw->AddRectFilled(position, ImVec2(position.x + 4.0f, position.y + height),
                        stripe, 2.0f);
    ImFont* font = ImGui::GetFont();
    draw->AddText(font, font->FontSize,
                  ImVec2(position.x + 18.0f, position.y + 11.0f), text_color,
                  message.c_str(), nullptr, wrap_width);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::Spacing();
}

void ImGuiApp::renderEmptyState(const char* title, const char* hint) {
    ImGui::PushID(title);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorderSoft));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
    ImGui::BeginChild("##EmptyState", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    pushFont(heading_font_);
    ImGui::TextUnformatted(title);
    popFont(heading_font_);
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kFaint));
    ImGui::TextWrapped("%s", hint);
    ImGui::PopStyleColor();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    ImGui::PopID();
}

void ImGuiApp::renderOrdersPage() {
    renderPageHeader("Где моя посылка",
                     "Статус, маршрут и прогресс доставки по каждому заказу.");

    if (ghostButton("Обновить список", ImVec2(170.0f, 34.0f))) {
        refreshOrdersCache(true);
        order_status_message_ = "Список заказов обновлён.";
        order_status_is_error_ = false;
    } else {
        refreshOrdersCache(false);
    }

    ImGui::SameLine();
    int active_count = 0;
    for (const Order& order : cached_orders_) {
        if (order.Get_status() != OrderStatus::Delivered &&
            order.Get_status() != OrderStatus::Cancelled) {
            ++active_count;
        }
    }
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::Text("Всего: %zu | Активных: %d", cached_orders_.size(), active_count);
    ImGui::PopStyleColor();

    renderAlert(order_status_message_, order_status_is_error_);

    if (cached_orders_.empty()) {
        renderEmptyState("Посылок пока нет",
                         "Добавьте товар в разделе «Мой склад», дождитесь его "
                         "прибытия и оформите отправку.");
        return;
    }

    if (ImGui::BeginTable("ClientOrdersTable", 5,
                          ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_PadOuterX,
                          ImVec2(0.0f, 236.0f))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 60.0f);
        ImGui::TableSetupColumn("Вес", ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableSetupColumn("Транспорт", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Дистанция", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Статус", ImGuiTableColumnFlags_WidthFixed, 165.0f);
        ImGui::TableHeadersRow();

        for (const Order& order : cached_orders_) {
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);
            ImGui::Text("#%d", order.Get_id());

            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%.1f кг", order.Get_weight_kg());

            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(shortTransport(order.Get_transport()));

            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%.1f км", order.Get_route().distance_m / 1000.0);

            ImGui::TableSetColumnIndex(4);
            const StatusVisual visual = statusVisual(order.Get_status());
            badge(visual.label, visual.background, visual.foreground);

        }

        ImGui::EndTable();
    }

    ImGui::Spacing();
    pushFont(heading_font_);
    ImGui::TextUnformatted("Подробности");
    popFont(heading_font_);

    const std::vector<WarehouseItem> items =
        repo_.getWarehouseItems(active_client_id_);
    for (const Order& order : cached_orders_) {
        renderOrderCard(order, items);
    }
}

void ImGuiApp::renderOrderCard(const Order& order,
                               const std::vector<WarehouseItem>& items) {
    ImGui::PushID(order.Get_id());
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorderSoft));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
    ImGui::BeginChild("##OrderCard", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);

    pushFont(heading_font_);
    ImGui::Text("Посылка #%d", order.Get_id());
    popFont(heading_font_);
    ImGui::SameLine();
    const StatusVisual visual = statusVisual(order.Get_status());
    badge(visual.label, visual.background, visual.foreground);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::Text("| %s", shortTransport(order.Get_transport()));
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::Text("| %s | %.2f USD", tariffLabel(order.Get_delivery_tariff()),
                order.Get_delivery_price_usd());
    ImGui::PopStyleColor();

    const std::string& destination = order.Get_destination_address();
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextUnformatted("Куда:");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextWrapped("%s",
                       destination.empty() ? "адрес не указан" : destination.c_str());

    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::Text("Вес: %.1f кг | Дистанция: %.1f км | Создана: %s",
                order.Get_weight_kg(),
                order.Get_route().distance_m / 1000.0,
                formatArrival(order.Get_created_at()).c_str());
    ImGui::PopStyleColor();

    bool has_items = false;
    for (const WarehouseItem& item : items) {
        if (item.order_id != order.Get_id()) continue;
        if (!has_items) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kAccent));
            ImGui::TextUnformatted("Состав посылки");
            ImGui::PopStyleColor();
            has_items = true;
        }
        ImGui::BulletText("%s | %d кг", item.tracking_number.c_str(),
                          item.weight_kg);
    }

    ImGui::Spacing();
    switch (order.Get_status()) {
    case OrderStatus::Created:
    case OrderStatus::Assigned:
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
        ImGui::TextUnformatted("Подготовка к отправке на складе");
        ImGui::PopStyleColor();
        break;
    case OrderStatus::InTransit: {
        const double progress = simulation_
            ? simulation_->deliveryProgress(order)
            : 0.0;
        char overlay[16]{};
        std::snprintf(overlay, sizeof(overlay), "%.0f%%", progress * 100.0);
        accentProgress(static_cast<float>(progress), 18.0f, kAccent, overlay);
        const double remaining_seconds = simulation_
            ? (1.0 - progress) * simulation_->deliveryDelay(order).count() / 1000.0
            : 0.0;
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
        ImGui::Text("Осталось примерно %.0f сек | Пройдено %.1f из %.1f км",
                    remaining_seconds,
                    progress * order.Get_route().distance_m / 1000.0,
                    order.Get_route().distance_m / 1000.0);
        ImGui::PopStyleColor();
        break;
    }
    case OrderStatus::Delivered:
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kSuccess));
        ImGui::TextUnformatted("Доставлена получателю");
        ImGui::PopStyleColor();
        break;
    case OrderStatus::Cancelled:
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kDanger));
        ImGui::TextUnformatted("Отправка отменена");
        ImGui::PopStyleColor();
        break;
    }

    ImGui::Spacing();
    if (ghostButton(map_order_id_ == order.Get_id() ? "Скрыть карту" : "Показать карту", ImVec2(170, 34)))
        map_order_id_ = map_order_id_ == order.Get_id() ? 0 : order.Get_id();
    if (map_order_id_ == order.Get_id()) {
        if (!route_map_) route_map_ = std::make_unique<RouteMapView>();
        const double progress = order.Get_status() == OrderStatus::Delivered ? 1.0 :
            (order.Get_status() == OrderStatus::InTransit && simulation_ ? simulation_->deliveryProgress(order) : 0.0);
        route_map_->draw(order.Get_route(), progress, order.Get_transport(), order.Get_status() == OrderStatus::Cancelled);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    ImGui::Spacing();
}

void ImGuiApp::renderShipmentPage() {
    renderPageHeader("Отправить посылку",
                     "Соберите посылку из товаров на складе и выберите адрес доставки.");

    const std::vector<WarehouseItem> items =
        repo_.getWarehouseItems(active_client_id_);
    selected_item_ids_.erase(std::remove_if(selected_item_ids_.begin(), selected_item_ids_.end(),
        [&](int id) {
            return std::none_of(items.begin(), items.end(),
                [id](const WarehouseItem& item) { return item.id == id && item.available(); });
        }), selected_item_ids_.end());

    order_weight_kg_ = 0.0;
    int available_count = 0;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorderSoft));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 16.0f));
    ImGui::BeginChild("##ShipmentItems", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);

    pushFont(heading_font_);
    ImGui::TextUnformatted("1. Товары на складе");
    popFont(heading_font_);
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextWrapped("Отметьте товары, которые войдут в посылку.");
    ImGui::PopStyleColor();
    ImGui::Spacing();

    for (const WarehouseItem& item : items) {
        if (!item.available()) continue;
        ++available_count;
        auto selected = std::find(selected_item_ids_.begin(), selected_item_ids_.end(), item.id);
        bool checked = selected != selected_item_ids_.end();
        ImGui::PushID(item.id);
        const std::string label = item.tracking_number + "   |   " +
                                  std::to_string(item.weight_kg) + " кг";
        if (ImGui::Checkbox(label.c_str(), &checked)) {
            if (checked) selected_item_ids_.push_back(item.id);
            else selected_item_ids_.erase(selected);
        }
        ImGui::PopID();
        if (checked) order_weight_kg_ += item.weight_kg;
    }

    if (available_count == 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kFaint));
        ImGui::TextWrapped("Нет доступных товаров. Добавьте их в разделе «Мой склад» "
                           "и дождитесь прибытия.");
        ImGui::PopStyleColor();
    }

    softSeparator();
    const auto extra = LogisticService::weightDelay(order_weight_kg_);
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextUnformatted("Итого к отправке");
    ImGui::PopStyleColor();
    pushFont(title_font_);
    ImGui::Text("%.0f кг", order_weight_kg_);
    popFont(title_font_);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::Text("| дополнительное время: %lld ч.",
                static_cast<long long>(extra.count()));
    ImGui::PopStyleColor();

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorderSoft));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 16.0f));
    ImGui::BeginChild("##ShipmentAddress", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);

    pushFont(heading_font_);
    ImGui::TextUnformatted("2. Адрес доставки");
    popFont(heading_font_);
    ImGui::Spacing();

    if (ImGui::RadioButton("На мой адрес", use_account_address_)) {
        use_account_address_ = true;
        delivery_address_.open = false;
        delivery_address_.popup_requested = false;
    }
    ImGui::SameLine(0.0f, 24.0f);
    if (ImGui::RadioButton("На другой адрес", !use_account_address_))
        use_account_address_ = false;

    ImGui::Spacing();
    if (use_account_address_) {
        Client client;
        if (logistics_.findClient(active_client_id_, client)) {
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
            ImGui::TextWrapped("Доставим по адресу: %s", client.Get_address().c_str());
            ImGui::PopStyleColor();
        }
    } else {
        renderAddressInput("Адрес получателя", delivery_address_);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    DeliveryQuote selected_quote;
    if (!selected_item_ids_.empty()) {
    ImGui::Spacing();
    Client quote_client;
    Coordinates quote_destination;
    const bool has_quote_client = logistics_.findClient(active_client_id_, quote_client);
    if (has_quote_client) quote_destination = quote_client.Get_coords();
    if (!use_account_address_ && delivery_address_.selected)
        quote_destination = delivery_address_.selected->coordinates;
    const auto quote_time = std::chrono::steady_clock::now();
    if (has_quote_client && (quoted_weight_kg_ != order_weight_kg_ ||
        quoted_longitude_ != quote_destination.longitude ||
        quoted_latitude_ != quote_destination.latitude ||
        quote_time - quotes_refreshed_at_ >= std::chrono::seconds(1))) {
        const DeliveryTariff tariffs[] = {
            DeliveryTariff::Economy, DeliveryTariff::Standard, DeliveryTariff::Express
        };
        for (std::size_t i = 0; i < delivery_quotes_.size(); ++i)
            delivery_quotes_[i] = logistics_.quoteDelivery(
                order_weight_kg_, quote_destination, tariffs[i]);
        quoted_weight_kg_ = order_weight_kg_;
        quoted_longitude_ = quote_destination.longitude;
        quoted_latitude_ = quote_destination.latitude;
        quotes_refreshed_at_ = quote_time;
    } else if (!has_quote_client) {
        for (std::size_t i = 0; i < delivery_quotes_.size(); ++i)
            delivery_quotes_[i] = DeliveryQuote{static_cast<DeliveryTariff>(i),
                Transport::Car, 0.0, 0, false, "Не удалось определить адрес"};
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorderSoft));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 16.0f));
    ImGui::BeginChild("##ShipmentTariffs", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    pushFont(heading_font_);
    ImGui::TextUnformatted("3. Способ доставки");
    popFont(heading_font_);
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextWrapped("Цена и срок ориентировочные: маршрут оценивается по адресу и весу.");
    if (!use_account_address_ && !delivery_address_.selected)
        ImGui::TextWrapped("Выберите адрес из подсказок, чтобы обновить оценку для него.");
    ImGui::PopStyleColor();

    const DeliveryTariff tariffs[] = {
        DeliveryTariff::Economy, DeliveryTariff::Standard, DeliveryTariff::Express
    };
    for (std::size_t i = 0; i < 3; ++i) {
        const DeliveryTariff tariff = tariffs[i];
        const DeliveryQuote& quote = delivery_quotes_[i];
        ImGui::PushID(static_cast<int>(tariff));
        ImGui::BeginDisabled(!quote.available);
        const ImVec2 card_min = ImGui::GetCursorScreenPos();
        const float card_width = ImGui::GetContentRegionAvail().x;
        const float card_height = quote.available ? 78.0f : 60.0f;
        const bool selected = selected_delivery_tariff_ == tariff;
        if (ImGui::Selectable("##DeliveryOption", selected,
                              ImGuiSelectableFlags_None,
                              ImVec2(card_width, card_height)))
            selected_delivery_tariff_ = tariff;

        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 card_max(card_min.x + card_width, card_min.y + card_height);
        draw->AddRect(card_min, card_max,
                      ImGui::GetColorU32(colorOf(selected ? kAccent : kBorderSoft)), 8.0f);
        const ImU32 title_color = ImGui::GetColorU32(
            colorOf(quote.available ? kText : kMuted));
        const ImVec2 text_pos(card_min.x + 12.0f, card_min.y + 8.0f);
        const float font_size = ImGui::GetFontSize();
        draw->AddText(text_pos, title_color, tariffLabel(tariff));
        draw->AddText(ImVec2(text_pos.x + 100.0f, text_pos.y),
                      ImGui::GetColorU32(colorOf(kMuted)),
                      tariffDescription(tariff));
        char details[256];
        if (quote.available) {
            std::snprintf(details, sizeof(details),
                "Транспорт: %s | Цена: %.2f USD | Срок: около %d ч",
                shortTransport(quote.transport), quote.price_usd, quote.eta_hours);
        } else {
            std::snprintf(details, sizeof(details), "%s", quote.unavailable_reason.c_str());
        }
        draw->AddText(ImVec2(text_pos.x, text_pos.y + font_size + 10.0f),
                      ImGui::GetColorU32(colorOf(quote.available ? kMuted : kFaint)), details);
        ImGui::EndDisabled();
        ImGui::PopID();
        ImGui::Spacing();
    }
    selected_quote = delivery_quotes_[static_cast<std::size_t>(selected_delivery_tariff_)];
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    }

    ImGui::Spacing();
    ImGui::BeginDisabled(selected_item_ids_.empty() || !selected_quote.available || (!use_account_address_ &&
        (delivery_address_.localizing() || delivery_address_.pending_selection.has_value())));
    if (accentButton("Отправить посылку", ImVec2(-FLT_MIN, 46.0f))) {
        try {
            if (!use_account_address_ && delivery_address_.text[0] == '\0')
                throw std::invalid_argument("Укажите адрес доставки");
            const int order_id =
                logistics_.createShipment(active_client_id_, selected_item_ids_,
                    use_account_address_ ? "" : delivery_address_.text,
                    !use_account_address_ && delivery_address_.selected
                        ? &delivery_address_.selected->coordinates : nullptr,
                    selected_delivery_tariff_);

            if (simulation_ != nullptr) {
                simulation_->enqueue(order_id);
            }

            cancel_order_id_input_ = order_id;
            Order created_order;
            order_status_message_ = "Заказ создан, ID: " + std::to_string(order_id);
            if (repo_.findOrder(order_id, created_order)) {
                order_status_message_ += ". Тариф «" + std::string(tariffLabel(
                    created_order.Get_delivery_tariff())) + "», " +
                    formatMoney(created_order.Get_delivery_price_usd()) + " USD.";
            }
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

    if (selected_item_ids_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kFaint));
        ImGui::TextWrapped("Выберите хотя бы один товар, чтобы оформить отправку.");
        ImGui::PopStyleColor();
    }

    softSeparator();
    pushFont(heading_font_);
    ImGui::TextUnformatted("Отмена заказа");
    popFont(heading_font_);
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextWrapped("Введите ID посылки из вашего аккаунта, чтобы отменить доставку.");
    ImGui::PopStyleColor();
    ImGui::SetNextItemWidth(180.0f);
    ImGui::InputInt("##CancelOrderId", &cancel_order_id_input_, 0, 0);
    ImGui::SameLine();
    if (ghostButton("Отменить заказ", ImVec2(170.0f, 0.0f), true)) {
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

    renderAlert(order_status_message_, order_status_is_error_);
}

void ImGuiApp::renderWarehousePage() {
    renderPageHeader("Мой склад",
                     "Добавляйте реальные или учебные трек-номера и следите за их прибытием.");

    bool warehouse_busy = warehouse_task_.valid();
    if (warehouse_busy &&
        warehouse_task_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        const WarehouseAsyncResult result = warehouse_task_.get();
        warehouse_busy = false;
        if (result.client_id == active_client_id_) {
            warehouse_message_ = result.message;
            warehouse_message_is_error_ = result.is_error;
            if (result.clear_input) tracking_input_[0] = '\0';
        }
    }

    const bool real_tracking = logistics_.hasRealTracking();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorderSoft));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 16.0f));
    ImGui::BeginChild("##AddTracking", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);

    pushFont(heading_font_);
    ImGui::TextUnformatted("Добавить товар");
    popFont(heading_font_);
    ImGui::SameLine();
    if (real_tracking) {
        badge("17TRACK API активен", kSuccessSoft, kSuccess);
    } else {
        badge("Демо-режим (без TRACK17_API_KEY)", kWarningSoft, kWarning);
    }

    fieldLabel("Трек-номер");
    ImGui::BeginDisabled(warehouse_busy);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 190.0f);
    ImGui::InputTextWithHint(
        "##TrackingNumber",
        real_tracking ? "RR123456789BY или AL123456789BY" : "AL123456789BY",
        tracking_input_, sizeof(tracking_input_),
        ImGuiInputTextFlags_CharsUppercase);
    ImGui::SameLine();
    if (accentButton("Добавить товар", ImVec2(170.0f, 0.0f))) {
        const int client_id = active_client_id_;
        const std::string input_copy(tracking_input_);
        warehouse_message_ = "Отправляем запрос к сервису отслеживания...";
        warehouse_message_is_error_ = false;
        warehouse_task_ = std::async(std::launch::async, [this, client_id, input_copy]() {
            WarehouseAsyncResult res;
            res.client_id = client_id;
            try {
                const auto item = logistics_.registerWarehouseItem(client_id, input_copy);
                if (item.is_real_tracking) {
                    res.message = "Реальный трек " + item.tracking_number + " добавлен (" +
                        TrackingService::statusLabel(item.tracking_status) +
                        ", вес " + std::to_string(item.weight_kg) + " кг).";
                } else {
                    res.message = "Товар " + item.tracking_number + ", вес " +
                        std::to_string(item.weight_kg) + " кг. Прибудет: " +
                        formatArrival(item.arrives_at);
                }
                res.clear_input = true;
            } catch (const std::exception& error) {
                res.message = error.what();
                res.is_error = true;
            }
            return res;
        });
        warehouse_busy = true;
    }
    ImGui::EndDisabled();

    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    if (real_tracking) {
        ImGui::TextWrapped(
            "Реальные треки (8–40 латинских букв и цифр, например RR123456789BY) "
            "отслеживаются через 17TRACK API. Учебные треки AL123456789BY работают локально "
            "без расхода лимита.");
    } else {
        ImGui::TextWrapped(
            "Учебный трек: AL + 9 цифр + BY (например AL123456789BY). "
            "Чтобы отслеживать реальные посылки бесплатно через 17TRACK, задайте переменную "
            "окружения TRACK17_API_KEY перед запуском.");
    }
    ImGui::PopStyleColor();

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    renderAlert(warehouse_message_, warehouse_message_is_error_);

    const std::vector<WarehouseItem> items =
        repo_.getWarehouseItems(active_client_id_);
    if (items.empty()) {
        renderEmptyState("Склад пуст",
                         "Добавьте первый трек-номер, и товар появится здесь "
                         "после прибытия на склад.");
        return;
    }

    const bool has_active_real_items = std::any_of(
        items.begin(), items.end(),
        [](const WarehouseItem& it) { return it.is_real_tracking && it.order_id == 0; });
    if (real_tracking && has_active_real_items) {
        ImGui::BeginDisabled(warehouse_busy);
        if (ghostButton("Обновить все реальные треки", ImVec2(250.0f, 34.0f))) {
            const int client_id = active_client_id_;
            warehouse_message_ = "Обновляем статусы треков в 17TRACK...";
            warehouse_message_is_error_ = false;
            warehouse_task_ = std::async(std::launch::async, [this, client_id]() {
                WarehouseAsyncResult res;
                res.client_id = client_id;
                try {
                    const int count = logistics_.refreshAllWarehouseItems(client_id);
                    res.message = "Обновлено трек-номеров через 17TRACK: " + std::to_string(count);
                } catch (const std::exception& error) {
                    res.message = error.what();
                    res.is_error = true;
                }
                return res;
            });
            warehouse_busy = true;
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
    }

    const auto now = std::time(nullptr);
    for (const auto& item : items) {
        ImGui::PushID(item.id);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, colorOf(kSurfaceAlt));
        ImGui::PushStyleColor(ImGuiCol_Border, colorOf(kBorderSoft));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::BeginChild("##WarehouseItem", ImVec2(0.0f, 0.0f),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);

        pushFont(heading_font_);
        ImGui::TextUnformatted(item.tracking_number.c_str());
        popFont(heading_font_);
        ImGui::SameLine();
        if (item.order_id > 0) {
            const std::string label = "В посылке #" + std::to_string(item.order_id);
            badge(label.c_str(), kAccentSoft, kAccent);
        } else if (item.available(now)) {
            badge("На складе", kSuccessSoft, kSuccess);
        } else if (item.is_real_tracking) {
            const std::string status_text = TrackingService::statusLabel(item.tracking_status);
            const bool problem = (item.tracking_status == "Exception" ||
                                  item.tracking_status == "DeliveryFailure" ||
                                  item.tracking_status == "Expired");
            badge(status_text.c_str(),
                  problem ? kDangerSoft : kWarningSoft,
                  problem ? kDanger : kWarning);
        } else {
            badge("В пути", kWarningSoft, kWarning);
        }
        if (item.is_real_tracking) {
            ImGui::SameLine();
            badge("17TRACK", kAccentSoft, kAccent);
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
        if (item.is_real_tracking && !item.carrier.empty()) {
            ImGui::Text("| %s | %d кг", item.carrier.c_str(), item.weight_kg);
        } else {
            ImGui::Text("| %d кг", item.weight_kg);
        }
        ImGui::PopStyleColor();

        if (item.is_real_tracking) {
            if (!item.last_event.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kText));
                ImGui::TextWrapped("%s", item.last_event.c_str());
                ImGui::PopStyleColor();
            }
            if (item.last_synced_at > 0) {
                ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
                ImGui::Text("Синхронизация с 17TRACK: %s",
                            formatArrival(item.last_synced_at).c_str());
                ImGui::PopStyleColor();
            }
            if (item.order_id > 0) {
                ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
                ImGui::Text("Уже в составе заказа #%d", item.order_id);
                ImGui::PopStyleColor();
            } else if (item.available(now)) {
                ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kSuccess));
                ImGui::TextUnformatted("Доступен для отправки");
                ImGui::PopStyleColor();
            } else {
                ImGui::Spacing();
                ImGui::BeginDisabled(warehouse_busy);
                bool rendered_btn = false;
                if (real_tracking) {
                    rendered_btn = true;
                    if (ghostButton("Обновить статус", ImVec2(170.0f, 32.0f))) {
                        const int client_id = active_client_id_;
                        const int item_id = item.id;
                        warehouse_message_ = "Запрашиваем актуальный статус в 17TRACK...";
                        warehouse_message_is_error_ = false;
                        warehouse_task_ = std::async(std::launch::async, [this, client_id, item_id]() {
                            WarehouseAsyncResult res;
                            res.client_id = client_id;
                            try {
                                const auto updated = logistics_.refreshWarehouseItem(client_id, item_id);
                                res.message = "Трек " + updated.tracking_number + ": " +
                                    TrackingService::statusLabel(updated.tracking_status);
                            } catch (const std::exception& error) {
                                res.message = error.what();
                                res.is_error = true;
                            }
                            return res;
                        });
                        warehouse_busy = true;
                    }
                }
                if (rendered_btn) ImGui::SameLine();
                if (ghostButton("Подтвердить прибытие", ImVec2(205.0f, 32.0f))) {
                    try {
                        const auto updated =
                            logistics_.confirmWarehouseItemArrival(active_client_id_, item.id);
                        warehouse_message_ = "Товар " + updated.tracking_number +
                            " принят на склад и доступен для отправки.";
                        warehouse_message_is_error_ = false;
                    } catch (const std::exception& error) {
                        warehouse_message_ = error.what();
                        warehouse_message_is_error_ = true;
                    }
                }
                ImGui::EndDisabled();
            }
        } else if (item.order_id > 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
            ImGui::Text("Уже в составе заказа #%d", item.order_id);
            ImGui::PopStyleColor();
        } else if (item.available(now)) {
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kSuccess));
            ImGui::TextUnformatted("Доступен для отправки");
            ImGui::PopStyleColor();
        } else {
            const long long remaining =
                static_cast<long long>(item.arrives_at - now);
            const double total = static_cast<double>(item.arrives_at - item.registered_at);
            const float progress = total > 0.0
                ? static_cast<float>(1.0 - remaining / total)
                : 1.0f;
            accentProgress(progress, 8.0f, kWarning);
            ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
            ImGui::Text("Прибудет на склад: %s | Осталось %lld сек.",
                        formatArrival(item.arrives_at).c_str(), remaining);
            ImGui::PopStyleColor();
        }

        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        ImGui::PopID();
        ImGui::Spacing();
    }
}

void ImGuiApp::renderJournalPage() {
    renderPageHeader("Журнал", "Контрольные точки и история доставки ваших посылок.");
    if (!simulation_) {
        renderEmptyState("Журнал недоступен", "Сервис доставки не подключён.");
        return;
    }
    refreshOrdersCache(false);
    if (cached_orders_.empty()) {
        renderEmptyState("Событий пока нет", "Отправьте посылку, чтобы увидеть её путь.");
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kMuted));
    ImGui::TextWrapped("Время прохождения точек расчётное. Города — ориентиры рядом с "
        "автомобильным маршрутом, а не данные GPS.");
    ImGui::PopStyleColor();
    const auto now = std::time(nullptr);
    for (auto order = cached_orders_.rbegin(); order != cached_orders_.rend(); ++order) {
        ImGui::PushID(order->Get_id());
        softSeparator();
        pushFont(heading_font_);
        ImGui::Text("Посылка #%d", order->Get_id());
        popFont(heading_font_);
        for (const auto& entry : simulation_->deliveryJournal(*order, now)) {
            if (entry.timestamp != 0) {
                ImGui::PushStyleColor(ImGuiCol_Text, colorOf(kAccent));
                ImGui::TextUnformatted(formatArrival(entry.timestamp).c_str());
                ImGui::PopStyleColor();
            }
            ImGui::TextWrapped("%s", entry.message.c_str());
            ImGui::Spacing();
        }
        ImGui::PopID();
    }
}

void ImGuiApp::renderFrame() {
    if (active_client_id_ <= 0) {
        renderBackground();
        renderAuthScreen();
    } else {
        renderShell();
    }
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
        glClearColor(0.035f, 0.059f, 0.110f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window_);
    }
}

void ImGuiApp::shutdown() {
    if (warehouse_task_.valid()) {
        warehouse_task_.wait();
    }
    if (!initialized_) {
        return;
    }

    if (route_map_) route_map_->clear();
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
