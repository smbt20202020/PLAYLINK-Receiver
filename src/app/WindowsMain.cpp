#define UNICODE
#define _UNICODE
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/ReceiverWorker.hpp"
#include "core/ChannelProfile.hpp"
#include "output/OutputDevices.hpp"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace {

constexpr int ID_SERVER = 1001;
constexpr int ID_PORT = 1002;
constexpr int ID_STREAM_ID = 1003;
constexpr int ID_SECRET = 1004;
constexpr int ID_ROLE = 1005;
constexpr int ID_NDI = 1006;
constexpr int ID_SDI = 1007;
constexpr int ID_SDI_DEVICE = 1009;
constexpr int ID_STATUS = 1008;
constexpr int ID_START = 1101;
constexpr int ID_STOP = 1102;
constexpr UINT WM_APP_STATUS = WM_APP + 1;
constexpr UINT WM_APP_FRAME = WM_APP + 2;
constexpr UINT WM_APP_STOPPED = WM_APP + 3;

HWND g_status = nullptr;
HWND g_startButton = nullptr;
HWND g_stopButton = nullptr;
HFONT g_font = nullptr;
std::shared_ptr<playlink::app::ReceiverWorker> g_worker;
std::mutex g_frameMutex;
playlink::decode::DecodedFrame g_pendingFrame;
playlink::decode::DecodedFrame g_displayFrame;
std::atomic<bool> g_frameMessagePending{false};
bool g_closing = false;
bool g_stopPending = false;

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                            static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0) return L"Receiver status update.";
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        result.data(), length);
    return result;
}

std::string ReadText(HWND hwnd, int id) {
    HWND control = GetDlgItem(hwnd, id);
    const int length = GetWindowTextLengthW(control);
    if (length <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(control, wide.data(), length + 1);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), length,
                                           nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, result.data(), bytes,
                        nullptr, nullptr);
    return result;
}

HWND AddControl(HWND parent, const wchar_t* type, const wchar_t* text,
                DWORD style, int x, int y, int width, int height, int id = 0) {
    HWND control = CreateWindowExW(
        0, type, text, WS_CHILD | WS_VISIBLE | style,
        x, y, width, height, parent,
        id == 0 ? nullptr : reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    if (control && g_font) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    }
    return control;
}

void AddLabel(HWND parent, const wchar_t* text, int x, int y, int width, int height = 22) {
    AddControl(parent, L"STATIC", text, 0, x, y, width, height);
}

void SetStatus(const wchar_t* text) {
    if (g_status) SetWindowTextW(g_status, text);
}

void StopWorkerAsync(HWND hwnd) {
    if (!g_worker || g_stopPending) return;
    g_stopPending = true;
    EnableWindow(g_startButton, FALSE);
    EnableWindow(g_stopButton, FALSE);
    const auto worker = g_worker;
    std::thread([worker, hwnd]() {
        worker->Stop();
        PostMessageW(hwnd, WM_APP_STOPPED, 0, 0);
    }).detach();
}

void StartWorker(HWND hwnd) {
    if (g_worker && g_worker->IsRunning()) {
        SetStatus(L"Reception is already running.");
        return;
    }
    if (g_worker) {
        g_worker->Stop();
        g_worker.reset();
    }

    playlink::ingest::SrtIngestConfig config;
    config.channelId = "playlink-live";
    config.host = ReadText(hwnd, ID_SERVER);
    config.passphrase = ReadText(hwnd, ID_SECRET);
    config.streamId = ReadText(hwnd, ID_STREAM_ID);
    const int roleIndex = static_cast<int>(SendMessageW(
        GetDlgItem(hwnd, ID_ROLE), CB_GETCURSEL, 0, 0));
    config.role = roleIndex == 1
        ? playlink::core::TransportRole::Listener
        : playlink::core::TransportRole::Caller;

    const std::string portText = ReadText(hwnd, ID_PORT);
    try {
        std::size_t parsed = 0;
        const int port = std::stoi(portText, &parsed);
        if (parsed != portText.size() || port < 1 || port > 65535) {
            SetStatus(L"Enter a valid port between 1 and 65535.");
            return;
        }
        config.port = port;
    } catch (...) {
        SetStatus(L"Enter a valid port between 1 and 65535.");
        return;
    }

    if (config.role == playlink::core::TransportRole::Caller && config.host.empty()) {
        SetStatus(L"Enter the remote server address for Caller mode.");
        return;
    }

    g_worker = std::make_shared<playlink::app::ReceiverWorker>();
    std::string error;
    playlink::app::ReceiverOutputConfig outputConfig;
    outputConfig.ndiEnabled = IsDlgButtonChecked(hwnd, ID_NDI) == BST_CHECKED;
    outputConfig.ndiName = "PLAYLINK Receiver";
    outputConfig.sdiEnabled = IsDlgButtonChecked(hwnd, ID_SDI) == BST_CHECKED;
    outputConfig.sdiDevice = ReadText(hwnd, ID_SDI_DEVICE);
    const HWND target = hwnd;
    const bool started = g_worker->Start(
        std::move(config), std::move(outputConfig),
        [target](const std::string& message) {
            auto* wide = new std::wstring(Utf8ToWide(message));
            if (!PostMessageW(target, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(wide))) {
                delete wide;
            }
        },
        [target](const playlink::decode::DecodedFrame& frame) {
            bool postFrameMessage = false;
            {
                // Keep the pending-frame update and message-pending flag in
                // one critical section so the UI cannot clear the flag
                // between a producer's frame update and its PostMessage.
                std::lock_guard<std::mutex> lock(g_frameMutex);
                g_pendingFrame = frame;
                if (!g_frameMessagePending.exchange(true)) {
                    postFrameMessage = true;
                }
            }
            if (postFrameMessage && !PostMessageW(target, WM_APP_FRAME, 0, 0)) {
                std::lock_guard<std::mutex> lock(g_frameMutex);
                g_frameMessagePending.store(false);
            }
        },
        error);

    if (!started) {
        g_worker.reset();
        SetStatus(Utf8ToWide(error).c_str());
        return;
    }
    EnableWindow(g_startButton, FALSE);
    EnableWindow(g_stopButton, TRUE);
    SetStatus(L"Starting receiver worker...");
}

void PaintPreview(HDC dc) {
    RECT area{748, 125, 1068, 485};
    HBRUSH background = CreateSolidBrush(RGB(22, 25, 31));
    FillRect(dc, &area, background);
    DeleteObject(background);

    if (g_displayFrame.pixels.empty() || g_displayFrame.width <= 0 ||
        g_displayFrame.height <= 0) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(220, 225, 232));
        DrawTextW(dc, L"Waiting for decoded video...", -1, &area,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = g_displayFrame.width;
    info.bmiHeader.biHeight = -g_displayFrame.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    const int width = area.right - area.left;
    const int height = area.bottom - area.top;
    const double scale = (std::min)(
        static_cast<double>(width) / g_displayFrame.width,
        static_cast<double>(height) / g_displayFrame.height);
    const int drawWidth = static_cast<int>(g_displayFrame.width * scale);
    const int drawHeight = static_cast<int>(g_displayFrame.height * scale);
    const int x = area.left + (width - drawWidth) / 2;
    const int y = area.top + (height - drawHeight) / 2;
    StretchDIBits(dc, x, y, drawWidth, drawHeight, 0, 0,
                  g_displayFrame.width, g_displayFrame.height,
                  g_displayFrame.pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        g_font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        AddControl(hwnd, L"STATIC", L"PLAYLINK", SS_LEFT, 28, 20, 300, 38);
        AddControl(hwnd, L"STATIC", L"Professional live video receiver", SS_LEFT, 30, 55, 500, 24);

        AddControl(hwnd, L"BUTTON", L"Connection settings", BS_GROUPBOX, 24, 95, 690, 205);
        AddLabel(hwnd, L"Connection mode", 45, 125, 150);
        HWND role = AddControl(hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                               205, 122, 220, 160, ID_ROLE);
        SendMessageW(role, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Caller (connect to server)"));
        SendMessageW(role, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Listener (wait for caller)"));
        SendMessageW(role, CB_SETCURSEL, 0, 0);

        AddLabel(hwnd, L"Server address", 45, 165, 150);
        AddControl(hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 205, 162, 330, 26, ID_SERVER);
        AddLabel(hwnd, L"Port", 45, 202, 150);
        AddControl(hwnd, L"EDIT", L"9000", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL, 205, 199, 100, 26, ID_PORT);
        AddLabel(hwnd, L"Passphrase", 45, 239, 150);
        AddControl(hwnd, L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 205, 236, 330, 26, ID_SECRET);
        AddLabel(hwnd, L"Stream ID (optional)", 45, 273, 150);
        AddControl(hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 205, 270, 430, 26, ID_STREAM_ID);

        AddControl(hwnd, L"BUTTON", L"Video outputs",
                   BS_GROUPBOX, 24, 315, 690, 100);
        AddControl(hwnd, L"BUTTON", L"NDI output", BS_AUTOCHECKBOX, 48, 350, 150, 26, ID_NDI);
#if !defined(PLAYLINK_HAS_NDI)
        EnableWindow(GetDlgItem(hwnd, ID_NDI), FALSE);
#endif
        AddControl(hwnd, L"BUTTON", L"DeckLink SDI output", BS_AUTOCHECKBOX, 230, 350, 280, 26, ID_SDI);
        AddLabel(hwnd, L"Detected DeckLink device", 48, 382, 160, 24);
        HWND deckLinkDevices = AddControl(hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                                          215, 378, 400, 180, ID_SDI_DEVICE);
#if defined(PLAYLINK_HAS_DECKLINK)
        std::vector<std::string> detectedDevices;
        std::string discoveryError;
        if (playlink::output::DeckLinkOutput::EnumerateDevices(detectedDevices, discoveryError)) {
            for (const auto& device : detectedDevices) {
                const std::wstring label = Utf8ToWide(device);
                SendMessageW(deckLinkDevices, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            }
            SendMessageW(deckLinkDevices, CB_SETCURSEL, 0, 0);
            EnableWindow(GetDlgItem(hwnd, ID_SDI), TRUE);
        } else {
            const std::wstring label = Utf8ToWide(discoveryError);
            SendMessageW(deckLinkDevices, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            SendMessageW(deckLinkDevices, CB_SETCURSEL, 0, 0);
            EnableWindow(GetDlgItem(hwnd, ID_SDI), FALSE);
            EnableWindow(deckLinkDevices, FALSE);
        }
#else
        SendMessageW(deckLinkDevices, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"DeckLink SDK not included in this build"));
        SendMessageW(deckLinkDevices, CB_SETCURSEL, 0, 0);
        EnableWindow(deckLinkDevices, FALSE);
        EnableWindow(GetDlgItem(hwnd, ID_SDI), FALSE);
#endif
        AddLabel(hwnd, L"Install Blackmagic Desktop Video drivers separately. Output mode follows the incoming video format.",
                 48, 410, 635, 22);

        AddControl(hwnd, L"BUTTON", L"Receiver status", BS_GROUPBOX, 24, 430, 690, 120);
        g_status = AddControl(hwnd, L"STATIC",
            L"Ready. Configure the SRT endpoint and select Start reception.",
            SS_LEFT | SS_NOPREFIX, 48, 462, 635, 78);

        AddControl(hwnd, L"BUTTON", L"Live preview", BS_GROUPBOX, 730, 95, 355, 440);
        AddControl(hwnd, L"STATIC", L"Decoded video preview (BGRA)", SS_LEFT, 748, 105, 320, 20);
        g_startButton = AddControl(hwnd, L"BUTTON", L"Start reception",
                                   BS_PUSHBUTTON, 470, 565, 115, 34, ID_START);
        g_stopButton = AddControl(hwnd, L"BUTTON", L"Stop",
                                  BS_PUSHBUTTON | WS_DISABLED, 600, 565, 90, 34, ID_STOP);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case ID_START:
            StartWorker(hwnd);
            return 0;
        case ID_STOP:
            SetStatus(L"Stopping receiver...");
            StopWorkerAsync(hwnd);
            SetStatus(L"Stopping receiver; the window will remain responsive.");
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case ID_NDI:
        case ID_SDI:
            return 0;
        default:
            break;
        }
        return 0;
    case WM_APP_STATUS: {
        std::unique_ptr<std::wstring> status(reinterpret_cast<std::wstring*>(lParam));
        if (status && !g_closing) {
            SetStatus(status->c_str());
            // A connection or decode failure can end the worker without the
            // user pressing Stop. Re-enable Start once the worker has exited.
            if (g_worker && !g_worker->IsRunning() && !g_stopPending) {
                EnableWindow(g_startButton, TRUE);
                EnableWindow(g_stopButton, FALSE);
            }
        }
        return 0;
    }
    case WM_APP_STOPPED:
        g_stopPending = false;
        g_worker.reset();
        if (g_closing) {
            DestroyWindow(hwnd);
        } else {
            EnableWindow(g_startButton, TRUE);
            SetStatus(L"Reception stopped.");
        }
        return 0;
    case WM_APP_FRAME: {
        {
            std::lock_guard<std::mutex> lock(g_frameMutex);
            g_displayFrame = std::move(g_pendingFrame);
            g_frameMessagePending.store(false);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        PaintPreview(dc);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_CLOSE:
        g_closing = true;
        if (g_worker) {
            StopWorkerAsync(hwnd);
        } else {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    const wchar_t className[] = L"PLAYLINKReceiverMainWindow";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = className;
    if (!RegisterClassExW(&wc)) return 1;

    HWND hwnd = CreateWindowExW(
        0, className, L"PLAYLINK Receiver",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 1120, 680,
        nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;

    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
