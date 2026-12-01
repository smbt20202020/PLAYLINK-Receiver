#define UNICODE
#define _UNICODE
#include <windows.h>

#include <string>

namespace {

constexpr int ID_SERVER = 1001;
constexpr int ID_PORT = 1002;
constexpr int ID_STREAM = 1003;
constexpr int ID_SECRET = 1004;
constexpr int ID_ROLE = 1005;
constexpr int ID_NDI = 1006;
constexpr int ID_SDI = 1007;
constexpr int ID_STATUS = 1008;

HWND g_status = nullptr;
HFONT g_font = nullptr;

HWND AddControl(HWND parent, const wchar_t* type, const wchar_t* text,
                DWORD style, int x, int y, int width, int height, int id = 0) {
    HWND control = CreateWindowExW(
        0, type, text, WS_CHILD | WS_VISIBLE | style,
        x, y, width, height, parent,
        id == 0 ? nullptr : reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    if (control && g_font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return control;
}

void AddLabel(HWND parent, const wchar_t* text, int x, int y, int width, int height = 22) {
    AddControl(parent, L"STATIC", text, 0, x, y, width, height);
}

void SetStatus(const wchar_t* text) {
    if (g_status) SetWindowTextW(g_status, text);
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
        AddLabel(hwnd, L"Stream ID", 45, 239, 150);
        AddControl(hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 205, 236, 330, 26, ID_STREAM);
        AddLabel(hwnd, L"Passphrase", 45, 276, 150);
        AddControl(hwnd, L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 205, 273, 330, 26, ID_SECRET);

        AddControl(hwnd, L"BUTTON", L"Video outputs (selection UI; routing integration pending)",
                   BS_GROUPBOX, 24, 315, 690, 100);
        AddControl(hwnd, L"BUTTON", L"NDI output", BS_AUTOCHECKBOX, 48, 350, 150, 26, ID_NDI);
        AddControl(hwnd, L"BUTTON", L"DeckLink SDI output", BS_AUTOCHECKBOX, 230, 350, 190, 26, ID_SDI);
        AddLabel(hwnd, L"Device drivers and the NDI runtime are installed separately by the operator.",
                 48, 382, 620, 22);

        AddControl(hwnd, L"BUTTON", L"Receiver status", BS_GROUPBOX, 24, 430, 690, 105);
        g_status = AddControl(hwnd, L"STATIC",
            L"Interface ready. Live SRT-to-output control binding is the next development stage.",
            SS_LEFT, 48, 465, 635, 45);
        if (g_status) SendMessageW(g_status, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

        HWND start = AddControl(hwnd, L"BUTTON", L"Start reception",
                                BS_PUSHBUTTON | WS_DISABLED, 470, 555, 115, 32, 1101);
        HWND stop = AddControl(hwnd, L"BUTTON", L"Stop", BS_PUSHBUTTON | WS_DISABLED,
                               600, 555, 90, 32, 1102);
        (void)start;
        (void)stop;
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == ID_NDI || LOWORD(wParam) == ID_SDI) {
            SetStatus(L"Output preference changed. Actual NDI/SDI routing is not connected yet.");
            return 0;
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
        CW_USEDEFAULT, CW_USEDEFAULT, 760, 650,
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
