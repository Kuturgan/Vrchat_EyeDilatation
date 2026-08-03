#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace
{
    constexpr UINT_PTR kTimerId = 1;
    constexpr int kHistorySize = 240;
    constexpr UINT kIdlePollMs = 500;
    constexpr int kMaxCurvePoints = 64;
    constexpr float kCurveMinLuminance = 0.001F;
    constexpr float kCurveMaxLuminance = 1.0F;
    constexpr float kCurvePointMinGap = 0.000001F;

    enum ControlId
    {
        IDC_IP = 1001,
        IDC_PORT,
        IDC_OSC_PATH,
        IDC_RATE,
        IDC_START,
        IDC_STOP,
        IDC_APPLY,
        IDC_STATUS,
        IDC_METRICS,
        IDC_CURVE_LIST,
        IDC_POINT_LUMINANCE,
        IDC_POINT_DILATION,
        IDC_POINT_APPLY,
        IDC_POINT_ADD,
        IDC_POINT_DELETE,
        IDC_CURVE_RESET,
    };

    struct CurvePoint
    {
        float luminance{};
        float dilation{};
    };

    std::vector<CurvePoint> MakeDefaultCurve()
    {
        return {
            { 0.001F, 1.00F },
            { 0.010F, 0.25F },
            { 0.100F, 0.50F },
            { 0.200F, 0.75F },
            { 0.300F, 0.00F },
        };
    }

    struct AppState
    {
        HWND window{};
        HWND ipEdit{};
        HWND portEdit{};
        HWND pathEdit{};
        HWND rateEdit{};
        HWND statusLabel{};
        HWND metricsLabel{};

        HWND curveList{};
        HWND pointLuminanceEdit{};
        HWND pointDilationEdit{};

        SOCKET socketFd{ INVALID_SOCKET };
        sockaddr_in targetAddr{};
        bool running{ false };

        std::string ip{ "127.0.0.1" };
        int port{ 9000 };
        std::string oscPath{ "/avatar/parameters/FT/v2/PupilDilation" };
        int sampleRateHz{ 10 };

        HWND vrchatWindow{};
        float lastLuminance{ 0.0F };
        float lastDilation{ 0.0F };
        std::vector<float> dilationHistory{};

        std::vector<CurvePoint> curve{ MakeDefaultCurve() };
        int selectedPoint{ 0 };
        bool draggingPoint{ false };

        std::wstring configPath{};
    };

    RECT GetCurveRect()
    {
        return RECT{ 20, 180, 715, 565 };
    }

    RECT GetHistoryRect()
    {
        return RECT{ 20, 620, 970, 730 };
    }

    float Clamp01(float value)
    {
        return std::clamp(value, 0.0F, 1.0F);
    }

    std::wstring ToWide(const std::string& value)
    {
        if (value.empty())
        {
            return {};
        }

        const int size = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
        if (size <= 1)
        {
            return {};
        }

        std::wstring out(static_cast<size_t>(size), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, out.data(), size);
        out.pop_back();
        return out;
    }

    std::string ToUtf8(const std::wstring& value)
    {
        if (value.empty())
        {
            return {};
        }

        const int size = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (size <= 1)
        {
            return {};
        }

        std::string out(static_cast<size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, out.data(), size, nullptr, nullptr);
        out.pop_back();
        return out;
    }

    std::wstring GetControlText(HWND control)
    {
        if (!control)
        {
            return {};
        }

        const int len = GetWindowTextLengthW(control);
        std::wstring text(static_cast<size_t>(len) + 1, L'\0');
        if (len > 0)
        {
            GetWindowTextW(control, text.data(), len + 1);
        }
        text.resize(static_cast<size_t>(len));
        return text;
    }

    void SetStatus(AppState& app, const std::wstring& text)
    {
        if (app.statusLabel)
        {
            SetWindowTextW(app.statusLabel, text.c_str());
        }
    }

    void SortAndValidateCurve(AppState& app)
    {
        for (CurvePoint& point : app.curve)
        {
            point.luminance = std::clamp(point.luminance, kCurveMinLuminance, kCurveMaxLuminance);
            point.dilation = Clamp01(point.dilation);
        }

        std::sort(
            app.curve.begin(),
            app.curve.end(),
            [](const CurvePoint& a, const CurvePoint& b)
            {
                return a.luminance < b.luminance;
            });

        app.curve.erase(
            std::unique(
                app.curve.begin(),
                app.curve.end(),
                [](const CurvePoint& a, const CurvePoint& b)
                {
                    return std::fabs(a.luminance - b.luminance) < kCurvePointMinGap;
                }),
            app.curve.end());

        if (app.curve.size() < 2)
        {
            app.curve = MakeDefaultCurve();
        }

        app.selectedPoint = std::clamp(app.selectedPoint, 0, static_cast<int>(app.curve.size()) - 1);
    }

    float ComputeDilation(const AppState& app, float luminance)
    {
        if (app.curve.empty())
        {
            return 0.0F;
        }

        const float light = std::clamp(luminance, kCurveMinLuminance, kCurveMaxLuminance);

        if (light <= app.curve.front().luminance)
        {
            return Clamp01(app.curve.front().dilation);
        }

        if (light >= app.curve.back().luminance)
        {
            return Clamp01(app.curve.back().dilation);
        }

        for (size_t i = 0; i + 1 < app.curve.size(); ++i)
        {
            const CurvePoint& a = app.curve[i];
            const CurvePoint& b = app.curve[i + 1];

            if (light >= a.luminance && light <= b.luminance)
            {
                const float range = std::max(b.luminance - a.luminance, kCurvePointMinGap);
                const float t = Clamp01((light - a.luminance) / range);
                return Clamp01(a.dilation + t * (b.dilation - a.dilation));
            }
        }

        return Clamp01(app.curve.back().dilation);
    }

    void UpdatePointEditorUi(const AppState& app)
    {
        if (app.curve.empty() || app.selectedPoint < 0 || app.selectedPoint >= static_cast<int>(app.curve.size()))
        {
            return;
        }

        const CurvePoint& point = app.curve[static_cast<size_t>(app.selectedPoint)];
        wchar_t buffer[64]{};

        swprintf_s(buffer, L"%.6f", point.luminance);
        SetWindowTextW(app.pointLuminanceEdit, buffer);

        swprintf_s(buffer, L"%.6f", point.dilation);
        SetWindowTextW(app.pointDilationEdit, buffer);
    }

    void UpdateCurveList(AppState& app)
    {
        if (!app.curveList)
        {
            return;
        }

        SendMessageW(app.curveList, WM_SETREDRAW, FALSE, 0);
        SendMessageW(app.curveList, LB_RESETCONTENT, 0, 0);

        for (size_t i = 0; i < app.curve.size(); ++i)
        {
            wchar_t row[128]{};
            swprintf_s(
                row,
                L"%02zu   %.6f  ->  %.3f",
                i + 1,
                app.curve[i].luminance,
                app.curve[i].dilation);
            SendMessageW(app.curveList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row));
        }

        if (!app.curve.empty())
        {
            app.selectedPoint = std::clamp(app.selectedPoint, 0, static_cast<int>(app.curve.size()) - 1);
            SendMessageW(app.curveList, LB_SETCURSEL, static_cast<WPARAM>(app.selectedPoint), 0);
        }

        SendMessageW(app.curveList, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(app.curveList, nullptr, TRUE);
        UpdatePointEditorUi(app);
    }

    void ApplyStateToUi(AppState& app)
    {
        SetWindowTextW(app.ipEdit, ToWide(app.ip).c_str());
        SetWindowTextW(app.pathEdit, ToWide(app.oscPath).c_str());

        wchar_t numericText[64]{};
        swprintf_s(numericText, L"%d", app.port);
        SetWindowTextW(app.portEdit, numericText);

        swprintf_s(numericText, L"%d", app.sampleRateHz);
        SetWindowTextW(app.rateEdit, numericText);

        UpdateCurveList(app);
    }

    std::wstring GetConfigPath()
    {
        wchar_t modulePath[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
        if (len == 0 || len >= MAX_PATH)
        {
            return L"eye_dilation_settings.ini";
        }

        std::wstring path(modulePath, len);
        const size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
        {
            path = path.substr(0, slash + 1);
        }
        else
        {
            path.clear();
        }

        path += L"eye_dilation_settings.ini";
        return path;
    }

    void LoadSettings(AppState& app)
    {
        app.configPath = GetConfigPath();

        wchar_t buffer[512]{};
        GetPrivateProfileStringW(
            L"Settings",
            L"Ip",
            ToWide(app.ip).c_str(),
            buffer,
            static_cast<DWORD>(std::size(buffer)),
            app.configPath.c_str());
        app.ip = ToUtf8(buffer);

        GetPrivateProfileStringW(
            L"Settings",
            L"OscPath",
            ToWide(app.oscPath).c_str(),
            buffer,
            static_cast<DWORD>(std::size(buffer)),
            app.configPath.c_str());
        app.oscPath = ToUtf8(buffer);

        app.port = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"Port", app.port, app.configPath.c_str()));
        app.sampleRateHz = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"SampleRateHz", app.sampleRateHz, app.configPath.c_str()));

        const int curveCount = std::clamp(
            static_cast<int>(GetPrivateProfileIntW(L"Curve", L"Count", 0, app.configPath.c_str())),
            0,
            kMaxCurvePoints);

        std::vector<CurvePoint> loadedCurve;
        for (int i = 0; i < curveCount; ++i)
        {
            wchar_t key[32]{};
            swprintf_s(key, L"Point%d", i);

            buffer[0] = L'\0';
            GetPrivateProfileStringW(
                L"Curve",
                key,
                L"",
                buffer,
                static_cast<DWORD>(std::size(buffer)),
                app.configPath.c_str());

            float luminance = 0.0F;
            float dilation = 0.0F;
            if (swscanf_s(buffer, L"%f,%f", &luminance, &dilation) == 2)
            {
                loadedCurve.push_back({ luminance, dilation });
            }
        }

        if (loadedCurve.size() >= 2)
        {
            app.curve = std::move(loadedCurve);
        }

        SortAndValidateCurve(app);
    }

    void SaveSettings(const AppState& app)
    {
        if (app.configPath.empty())
        {
            return;
        }

        WritePrivateProfileStringW(L"Settings", L"Ip", ToWide(app.ip).c_str(), app.configPath.c_str());
        WritePrivateProfileStringW(L"Settings", L"OscPath", ToWide(app.oscPath).c_str(), app.configPath.c_str());

        wchar_t numericText[64]{};
        swprintf_s(numericText, L"%d", app.port);
        WritePrivateProfileStringW(L"Settings", L"Port", numericText, app.configPath.c_str());

        swprintf_s(numericText, L"%d", app.sampleRateHz);
        WritePrivateProfileStringW(L"Settings", L"SampleRateHz", numericText, app.configPath.c_str());

        const int oldCurveCount = static_cast<int>(GetPrivateProfileIntW(L"Curve", L"Count", 0, app.configPath.c_str()));
        swprintf_s(numericText, L"%zu", app.curve.size());
        WritePrivateProfileStringW(L"Curve", L"Count", numericText, app.configPath.c_str());

        for (size_t i = 0; i < app.curve.size(); ++i)
        {
            wchar_t key[32]{};
            wchar_t value[96]{};
            swprintf_s(key, L"Point%zu", i);
            swprintf_s(value, L"%.9f,%.9f", app.curve[i].luminance, app.curve[i].dilation);
            WritePrivateProfileStringW(L"Curve", key, value, app.configPath.c_str());
        }

        for (int i = static_cast<int>(app.curve.size()); i < oldCurveCount; ++i)
        {
            wchar_t key[32]{};
            swprintf_s(key, L"Point%d", i);
            WritePrivateProfileStringW(L"Curve", key, nullptr, app.configPath.c_str());
        }
    }

    bool ReadConfigFromUi(AppState& app)
    {
        app.ip = ToUtf8(GetControlText(app.ipEdit));
        app.oscPath = ToUtf8(GetControlText(app.pathEdit));
        app.port = static_cast<int>(std::wcstol(GetControlText(app.portEdit).c_str(), nullptr, 10));
        app.sampleRateHz = static_cast<int>(std::wcstol(GetControlText(app.rateEdit).c_str(), nullptr, 10));

        app.sampleRateHz = std::clamp(app.sampleRateHz, 1, 120);
        app.port = std::clamp(app.port, 1, 65535);

        if (app.ip.empty() || app.oscPath.empty())
        {
            SetStatus(app, L"IP or OSC path is empty.");
            return false;
        }

        ApplyStateToUi(app);
        return true;
    }

    float CurveXRatioFromLuminance(float luminance)
    {
        const float clamped = std::clamp(luminance, kCurveMinLuminance, kCurveMaxLuminance);
        const float minLog = std::log10(kCurveMinLuminance);
        const float maxLog = std::log10(kCurveMaxLuminance);
        return Clamp01((std::log10(clamped) - minLog) / (maxLog - minLog));
    }

    float LuminanceFromCurveXRatio(float ratio)
    {
        const float minLog = std::log10(kCurveMinLuminance);
        const float maxLog = std::log10(kCurveMaxLuminance);
        return std::pow(10.0F, minLog + Clamp01(ratio) * (maxLog - minLog));
    }

    int CurveXFromLuminance(const RECT& rect, float luminance)
    {
        const int width = std::max(1L, rect.right - rect.left);
        return rect.left + static_cast<int>(CurveXRatioFromLuminance(luminance) * static_cast<float>(width));
    }

    int CurveYFromDilation(const RECT& rect, float dilation)
    {
        const int height = std::max(1L, rect.bottom - rect.top);
        return rect.bottom - static_cast<int>(Clamp01(dilation) * static_cast<float>(height));
    }

    float LuminanceFromCurveX(const RECT& rect, int x)
    {
        const int width = std::max(1L, rect.right - rect.left);
        const float ratio = static_cast<float>(x - rect.left) / static_cast<float>(width);
        return LuminanceFromCurveXRatio(ratio);
    }

    float DilationFromCurveY(const RECT& rect, int y)
    {
        const int height = std::max(1L, rect.bottom - rect.top);
        return Clamp01(static_cast<float>(rect.bottom - y) / static_cast<float>(height));
    }

    int HitTestCurvePoint(const AppState& app, int mouseX, int mouseY)
    {
        const RECT rect = GetCurveRect();
        constexpr int hitRadius = 10;
        constexpr int hitRadiusSquared = hitRadius * hitRadius;

        int bestIndex = -1;
        int bestDistance = hitRadiusSquared + 1;

        for (size_t i = 0; i < app.curve.size(); ++i)
        {
            const int x = CurveXFromLuminance(rect, app.curve[i].luminance);
            const int y = CurveYFromDilation(rect, app.curve[i].dilation);
            const int dx = mouseX - x;
            const int dy = mouseY - y;
            const int distance = dx * dx + dy * dy;

            if (distance <= hitRadiusSquared && distance < bestDistance)
            {
                bestIndex = static_cast<int>(i);
                bestDistance = distance;
            }
        }

        return bestIndex;
    }

    void DrawCurveGraph(const AppState& app, HDC hdc)
    {
        const RECT rect = GetCurveRect();
        FillRect(hdc, &rect, reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

        HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(48, 48, 48));
        HGDIOBJ oldPen = SelectObject(hdc, gridPen);

        const std::array<float, 7> xTicks{ 0.001F, 0.003F, 0.010F, 0.030F, 0.100F, 0.300F, 1.000F };
        for (float tick : xTicks)
        {
            const int x = CurveXFromLuminance(rect, tick);
            MoveToEx(hdc, x, rect.top, nullptr);
            LineTo(hdc, x, rect.bottom);
        }

        for (int i = 0; i <= 4; ++i)
        {
            const float dilation = static_cast<float>(i) / 4.0F;
            const int y = CurveYFromDilation(rect, dilation);
            MoveToEx(hdc, rect.left, y, nullptr);
            LineTo(hdc, rect.right, y);
        }

        SelectObject(hdc, oldPen);
        DeleteObject(gridPen);

        HPEN curvePen = CreatePen(PS_SOLID, 2, RGB(0, 220, 120));
        SelectObject(hdc, curvePen);

        constexpr int samples = 400;
        for (int i = 0; i < samples; ++i)
        {
            const float ratio = static_cast<float>(i) / static_cast<float>(samples - 1);
            const float luminance = LuminanceFromCurveXRatio(ratio);
            const float dilation = ComputeDilation(app, luminance);
            const int x = rect.left + static_cast<int>(ratio * static_cast<float>(rect.right - rect.left));
            const int y = CurveYFromDilation(rect, dilation);

            if (i == 0)
            {
                MoveToEx(hdc, x, y, nullptr);
            }
            else
            {
                LineTo(hdc, x, y);
            }
        }

        SelectObject(hdc, oldPen);
        DeleteObject(curvePen);

        for (size_t i = 0; i < app.curve.size(); ++i)
        {
            const int x = CurveXFromLuminance(rect, app.curve[i].luminance);
            const int y = CurveYFromDilation(rect, app.curve[i].dilation);
            const bool selected = static_cast<int>(i) == app.selectedPoint;

            HBRUSH brush = CreateSolidBrush(selected ? RGB(255, 200, 40) : RGB(0, 220, 120));
            HGDIOBJ oldBrush = SelectObject(hdc, brush);
            HPEN pointPen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
            SelectObject(hdc, pointPen);

            const int radius = selected ? 7 : 5;
            Ellipse(hdc, x - radius, y - radius, x + radius + 1, y + radius + 1);

            SelectObject(hdc, oldPen);
            SelectObject(hdc, oldBrush);
            DeleteObject(pointPen);
            DeleteObject(brush);
        }

        if (app.lastLuminance > 0.0F)
        {
            const float shownLuminance = std::clamp(app.lastLuminance, kCurveMinLuminance, kCurveMaxLuminance);
            const int x = CurveXFromLuminance(rect, shownLuminance);
            const int y = CurveYFromDilation(rect, app.lastDilation);

            HPEN currentPen = CreatePen(PS_SOLID, 2, RGB(255, 70, 70));
            SelectObject(hdc, currentPen);
            MoveToEx(hdc, x - 7, y, nullptr);
            LineTo(hdc, x + 8, y);
            MoveToEx(hdc, x, y - 7, nullptr);
            LineTo(hdc, x, y + 8);
            SelectObject(hdc, oldPen);
            DeleteObject(currentPen);
        }

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(230, 230, 230));
        const wchar_t* curveTitle = L"Editable luminance -> dilation curve (logarithmic X axis)";
        TextOutW(hdc, rect.left, rect.top - 23, curveTitle, static_cast<int>(wcslen(curveTitle)));

        SetTextColor(hdc, RGB(100, 100, 100));
        for (float tick : xTicks)
        {
            const int x = CurveXFromLuminance(rect, tick);
            wchar_t label[32]{};
            if (tick < 0.01F)
            {
                swprintf_s(label, L"%.3f", tick);
            }
            else if (tick < 0.1F)
            {
                swprintf_s(label, L"%.2f", tick);
            }
            else
            {
                swprintf_s(label, L"%.1f", tick);
            }
            TextOutW(hdc, x - 15, rect.bottom + 5, label, static_cast<int>(wcslen(label)));
        }

        for (int i = 0; i <= 4; ++i)
        {
            const float value = static_cast<float>(i) / 4.0F;
            const int y = CurveYFromDilation(rect, value);
            wchar_t label[16]{};
            swprintf_s(label, L"%.2f", value);
            TextOutW(hdc, rect.left - 18, y - 8, label, static_cast<int>(wcslen(label)));
        }
    }

    void DrawHistoryGraph(const AppState& app, HDC hdc)
    {
        const RECT rect = GetHistoryRect();
        FillRect(hdc, &rect, reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

        HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(48, 48, 48));
        HGDIOBJ oldPen = SelectObject(hdc, gridPen);
        for (int i = 1; i < 4; ++i)
        {
            const int y = rect.top + ((rect.bottom - rect.top) * i) / 4;
            MoveToEx(hdc, rect.left, y, nullptr);
            LineTo(hdc, rect.right, y);
        }
        SelectObject(hdc, oldPen);
        DeleteObject(gridPen);

        if (app.dilationHistory.size() > 1)
        {
            HPEN valuePen = CreatePen(PS_SOLID, 2, RGB(80, 170, 255));
            SelectObject(hdc, valuePen);

            const int width = rect.right - rect.left;
            const int height = rect.bottom - rect.top;
            const size_t count = app.dilationHistory.size();

            for (size_t i = 1; i < count; ++i)
            {
                const int x0 = rect.left + static_cast<int>((i - 1) * width / std::max<size_t>(1, kHistorySize - 1));
                const int x1 = rect.left + static_cast<int>(i * width / std::max<size_t>(1, kHistorySize - 1));
                const int y0 = rect.bottom - static_cast<int>(Clamp01(app.dilationHistory[i - 1]) * height);
                const int y1 = rect.bottom - static_cast<int>(Clamp01(app.dilationHistory[i]) * height);
                MoveToEx(hdc, x0, y0, nullptr);
                LineTo(hdc, x1, y1);
            }

            SelectObject(hdc, oldPen);
            DeleteObject(valuePen);
        }

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(230, 230, 230));
        const wchar_t* historyTitle = L"Dilation history";
        TextOutW(hdc, rect.left, rect.top - 21, historyTitle, static_cast<int>(wcslen(historyTitle)));
    }

    void DrawGraphs(const AppState& app, HDC hdc)
    {
        DrawCurveGraph(app, hdc);
        DrawHistoryGraph(app, hdc);
    }

    bool InitializeOsc(AppState& app)
    {
        if (app.socketFd != INVALID_SOCKET)
        {
            closesocket(app.socketFd);
            app.socketFd = INVALID_SOCKET;
        }

        app.socketFd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (app.socketFd == INVALID_SOCKET)
        {
            SetStatus(app, L"Unable to create UDP socket.");
            return false;
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<u_short>(app.port));
        if (InetPtonA(AF_INET, app.ip.c_str(), &addr.sin_addr) != 1)
        {
            closesocket(app.socketFd);
            app.socketFd = INVALID_SOCKET;
            SetStatus(app, L"Invalid IP address.");
            return false;
        }

        app.targetAddr = addr;
        return true;
    }

    bool EndsWithCaseInsensitive(const std::wstring& text, const std::wstring& suffix)
    {
        if (suffix.size() > text.size())
        {
            return false;
        }

        const size_t offset = text.size() - suffix.size();
        for (size_t i = 0; i < suffix.size(); ++i)
        {
            if (std::towlower(text[offset + i]) != std::towlower(suffix[i]))
            {
                return false;
            }
        }

        return true;
    }

    bool IsVrChatWindow(HWND hwnd, HWND selfWindow)
    {
        if (hwnd == selfWindow)
        {
            return false;
        }

        DWORD processId = 0;
        GetWindowThreadProcessId(hwnd, &processId);
        if (processId == 0)
        {
            return false;
        }

        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
        if (!process)
        {
            return false;
        }

        wchar_t processPath[MAX_PATH]{};
        DWORD pathSize = static_cast<DWORD>(std::size(processPath));
        const BOOL ok = QueryFullProcessImageNameW(process, 0, processPath, &pathSize);
        CloseHandle(process);

        if (!ok || pathSize == 0)
        {
            return false;
        }

        std::wstring path(processPath, pathSize);
        std::replace(path.begin(), path.end(), L'/', L'\\');
        const size_t slash = path.find_last_of(L'\\');
        const std::wstring exeName = slash == std::wstring::npos ? path : path.substr(slash + 1);
        return EndsWithCaseInsensitive(exeName, L"VRChat.exe");
    }

    HWND FindVrChatWindow(HWND selfWindow)
    {
        struct SearchContext
        {
            HWND found{};
            HWND selfWindow{};
        } context{};

        context.selfWindow = selfWindow;

        EnumWindows(
            [](HWND hwnd, LPARAM lParam) -> BOOL
            {
                auto* ctx = reinterpret_cast<SearchContext*>(lParam);
                if (!IsWindowVisible(hwnd) || !IsVrChatWindow(hwnd, ctx->selfWindow))
                {
                    return TRUE;
                }

                ctx->found = hwnd;
                return FALSE;
            },
            reinterpret_cast<LPARAM>(&context));

        return context.found;
    }

    std::optional<float> CaptureLuminance(HWND target)
    {
        if (!IsWindowVisible(target) || IsIconic(target))
        {
            return std::nullopt;
        }

        RECT clientRect{};
        if (!GetClientRect(target, &clientRect))
        {
            return std::nullopt;
        }

        POINT topLeft{ clientRect.left, clientRect.top };
        POINT bottomRight{ clientRect.right, clientRect.bottom };
        if (!ClientToScreen(target, &topLeft) || !ClientToScreen(target, &bottomRight))
        {
            return std::nullopt;
        }

        const int srcX = topLeft.x;
        const int srcY = topLeft.y;
        const int srcWidth = bottomRight.x - topLeft.x;
        const int srcHeight = bottomRight.y - topLeft.y;
        if (srcWidth <= 0 || srcHeight <= 0)
        {
            return std::nullopt;
        }

        constexpr int maxSampleWidth = 256;
        const int sampleWidth = std::min(srcWidth, maxSampleWidth);
        const int sampleHeight = std::max(1, srcHeight * sampleWidth / std::max(1, srcWidth));

        HDC screenDc = GetDC(nullptr);
        if (!screenDc)
        {
            return std::nullopt;
        }

        HDC sampleDc = CreateCompatibleDC(screenDc);
        if (!sampleDc)
        {
            ReleaseDC(nullptr, screenDc);
            return std::nullopt;
        }

        HBITMAP sampleBitmap = CreateCompatibleBitmap(screenDc, sampleWidth, sampleHeight);
        if (!sampleBitmap)
        {
            DeleteDC(sampleDc);
            ReleaseDC(nullptr, screenDc);
            return std::nullopt;
        }

        HGDIOBJ oldObject = SelectObject(sampleDc, sampleBitmap);
        SetStretchBltMode(sampleDc, HALFTONE);
        const bool captured = StretchBlt(
            sampleDc,
            0,
            0,
            sampleWidth,
            sampleHeight,
            screenDc,
            srcX,
            srcY,
            srcWidth,
            srcHeight,
            SRCCOPY) == TRUE;

        std::optional<float> result = std::nullopt;
        if (captured)
        {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = sampleWidth;
            bmi.bmiHeader.biHeight = -sampleHeight;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            std::vector<std::uint8_t> pixels(static_cast<size_t>(sampleWidth) * sampleHeight * 4);
            if (GetDIBits(
                sampleDc,
                sampleBitmap,
                0,
                static_cast<UINT>(sampleHeight),
                pixels.data(),
                &bmi,
                DIB_RGB_COLORS) != 0)
            {
                double sum = 0.0;
                const size_t pixelCount = static_cast<size_t>(sampleWidth) * sampleHeight;
                for (size_t i = 0; i < pixelCount; ++i)
                {
                    const float b = static_cast<float>(pixels[i * 4 + 0]) / 255.0F;
                    const float g = static_cast<float>(pixels[i * 4 + 1]) / 255.0F;
                    const float r = static_cast<float>(pixels[i * 4 + 2]) / 255.0F;

                    const float rLin = std::pow(r, 2.2F);
                    const float gLin = std::pow(g, 2.2F);
                    const float bLin = std::pow(b, 2.2F);
                    sum += (0.2126 * rLin) + (0.7152 * gLin) + (0.0722 * bLin);
                }

                result = Clamp01(static_cast<float>(sum / static_cast<double>(pixelCount)));
            }
        }

        SelectObject(sampleDc, oldObject);
        DeleteObject(sampleBitmap);
        DeleteDC(sampleDc);
        ReleaseDC(nullptr, screenDc);
        return result;
    }

    void AppendOscString(std::vector<std::uint8_t>& payload, const std::string& value)
    {
        payload.insert(payload.end(), value.begin(), value.end());
        payload.push_back(0);
        while ((payload.size() % 4) != 0)
        {
            payload.push_back(0);
        }
    }

    void AppendOscFloat(std::vector<std::uint8_t>& payload, float value)
    {
        std::uint32_t raw = 0;
        std::memcpy(&raw, &value, sizeof(float));
        payload.push_back(static_cast<std::uint8_t>((raw >> 24) & 0xFF));
        payload.push_back(static_cast<std::uint8_t>((raw >> 16) & 0xFF));
        payload.push_back(static_cast<std::uint8_t>((raw >> 8) & 0xFF));
        payload.push_back(static_cast<std::uint8_t>(raw & 0xFF));
    }

    bool SendOscValue(const AppState& app, float value)
    {
        if (app.socketFd == INVALID_SOCKET)
        {
            return false;
        }

        std::vector<std::uint8_t> payload;
        payload.reserve(128);
        AppendOscString(payload, app.oscPath);
        AppendOscString(payload, ",f");
        AppendOscFloat(payload, Clamp01(value));

        const int sent = sendto(
            app.socketFd,
            reinterpret_cast<const char*>(payload.data()),
            static_cast<int>(payload.size()),
            0,
            reinterpret_cast<const sockaddr*>(&app.targetAddr),
            sizeof(app.targetAddr));

        return sent == static_cast<int>(payload.size());
    }

    void UpdateMetrics(AppState& app)
    {
        wchar_t buffer[320]{};
        swprintf_s(
            buffer,
            L"Luminance: %.6f | Dilation: %.3f | Rate: %d Hz | Curve points: %zu",
            app.lastLuminance,
            app.lastDilation,
            app.sampleRateHz,
            app.curve.size());
        SetWindowTextW(app.metricsLabel, buffer);
    }

    void RefreshAfterCurveChange(AppState& app, bool sendValue)
    {
        app.lastDilation = ComputeDilation(app, app.lastLuminance);
        UpdateMetrics(app);

        if (sendValue && app.running && app.socketFd != INVALID_SOCKET)
        {
            SendOscValue(app, app.lastDilation);
        }

        InvalidateRect(app.window, nullptr, FALSE);
    }

    void OnSample(AppState& app)
    {
        if (!app.vrchatWindow || !IsWindow(app.vrchatWindow))
        {
            app.vrchatWindow = FindVrChatWindow(app.window);
        }

        if (!app.running)
        {
            SetStatus(app, app.vrchatWindow ? L"Idle - VRChat detected. Click Start." : L"Idle - VRChat not detected.");
            return;
        }

        if (!app.vrchatWindow)
        {
            SetStatus(app, L"Running - VRChat window not found. Waiting...");
            return;
        }

        const auto luminance = CaptureLuminance(app.vrchatWindow);
        if (!luminance.has_value())
        {
            SetStatus(app, L"Capture failed. Retrying...");
            return;
        }

        app.lastLuminance = luminance.value();
        app.lastDilation = ComputeDilation(app, app.lastLuminance);
        const bool sent = SendOscValue(app, app.lastDilation);

        app.dilationHistory.push_back(app.lastDilation);
        if (app.dilationHistory.size() > kHistorySize)
        {
            app.dilationHistory.erase(app.dilationHistory.begin());
        }

        UpdateMetrics(app);
        SetStatus(app, sent ? L"Running - OSC sent." : L"Running - OSC send failed.");
        InvalidateRect(app.window, nullptr, FALSE);
    }

    int FindNearestPointIndex(const AppState& app, float luminance, float dilation)
    {
        int bestIndex = 0;
        float bestDistance = 1e30F;

        for (size_t i = 0; i < app.curve.size(); ++i)
        {
            const float dx = std::log10(app.curve[i].luminance) - std::log10(luminance);
            const float dy = app.curve[i].dilation - dilation;
            const float distance = dx * dx + dy * dy;
            if (distance < bestDistance)
            {
                bestDistance = distance;
                bestIndex = static_cast<int>(i);
            }
        }

        return bestIndex;
    }

    bool AddCurvePoint(AppState& app, float luminance, float dilation)
    {
        if (app.curve.size() >= kMaxCurvePoints)
        {
            SetStatus(app, L"Maximum number of curve points reached.");
            return false;
        }

        luminance = std::clamp(luminance, kCurveMinLuminance, kCurveMaxLuminance);
        dilation = Clamp01(dilation);

        for (const CurvePoint& point : app.curve)
        {
            if (std::fabs(point.luminance - luminance) < kCurvePointMinGap)
            {
                SetStatus(app, L"A point already exists at almost the same luminance.");
                return false;
            }
        }

        app.curve.push_back({ luminance, dilation });
        SortAndValidateCurve(app);
        app.selectedPoint = FindNearestPointIndex(app, luminance, dilation);
        UpdateCurveList(app);
        SaveSettings(app);
        RefreshAfterCurveChange(app, true);
        SetStatus(app, L"Curve point added.");
        return true;
    }

    void AddAutomaticCurvePoint(AppState& app)
    {
        float luminance = 0.05F;

        if (app.lastLuminance >= kCurveMinLuminance && app.lastLuminance <= kCurveMaxLuminance)
        {
            bool available = true;
            for (const CurvePoint& point : app.curve)
            {
                if (std::fabs(point.luminance - app.lastLuminance) < kCurvePointMinGap)
                {
                    available = false;
                    break;
                }
            }

            if (available)
            {
                luminance = app.lastLuminance;
            }
        }
        else
        {
            float bestGap = -1.0F;
            for (size_t i = 0; i + 1 < app.curve.size(); ++i)
            {
                const float leftLog = std::log10(app.curve[i].luminance);
                const float rightLog = std::log10(app.curve[i + 1].luminance);
                const float gap = rightLog - leftLog;
                if (gap > bestGap)
                {
                    bestGap = gap;
                    luminance = std::pow(10.0F, (leftLog + rightLog) * 0.5F);
                }
            }
        }

        AddCurvePoint(app, luminance, ComputeDilation(app, luminance));
    }

    void DeleteSelectedCurvePoint(AppState& app)
    {
        if (app.curve.size() <= 2)
        {
            SetStatus(app, L"The curve must contain at least two points.");
            return;
        }

        if (app.selectedPoint < 0 || app.selectedPoint >= static_cast<int>(app.curve.size()))
        {
            return;
        }

        app.curve.erase(app.curve.begin() + app.selectedPoint);
        app.selectedPoint = std::min(app.selectedPoint, static_cast<int>(app.curve.size()) - 1);
        UpdateCurveList(app);
        SaveSettings(app);
        RefreshAfterCurveChange(app, true);
        SetStatus(app, L"Curve point deleted.");
    }

    void ApplySelectedPointFromUi(AppState& app)
    {
        if (app.selectedPoint < 0 || app.selectedPoint >= static_cast<int>(app.curve.size()))
        {
            return;
        }

        const std::wstring luminanceText = GetControlText(app.pointLuminanceEdit);
        const std::wstring dilationText = GetControlText(app.pointDilationEdit);

        wchar_t* lumEnd = nullptr;
        wchar_t* dilEnd = nullptr;
        const float luminance = std::wcstof(luminanceText.c_str(), &lumEnd);
        const float dilation = std::wcstof(dilationText.c_str(), &dilEnd);

        if (lumEnd == luminanceText.c_str() || dilEnd == dilationText.c_str())
        {
            SetStatus(app, L"Invalid luminance or dilation value.");
            return;
        }

        const float newLuminance = std::clamp(luminance, kCurveMinLuminance, kCurveMaxLuminance);
        const float newDilation = Clamp01(dilation);

        for (size_t i = 0; i < app.curve.size(); ++i)
        {
            if (static_cast<int>(i) != app.selectedPoint &&
                std::fabs(app.curve[i].luminance - newLuminance) < kCurvePointMinGap)
            {
                SetStatus(app, L"Another point already uses almost the same luminance.");
                return;
            }
        }

        app.curve[static_cast<size_t>(app.selectedPoint)] = { newLuminance, newDilation };
        SortAndValidateCurve(app);
        app.selectedPoint = FindNearestPointIndex(app, newLuminance, newDilation);
        UpdateCurveList(app);
        SaveSettings(app);
        RefreshAfterCurveChange(app, true);
        SetStatus(app, L"Curve point updated.");
    }

    void ResetCurve(AppState& app)
    {
        app.curve = MakeDefaultCurve();
        app.selectedPoint = 0;
        UpdateCurveList(app);
        SaveSettings(app);
        RefreshAfterCurveChange(app, true);
        SetStatus(app, L"Curve reset to default values.");
    }

    void MoveSelectedPoint(AppState& app, int mouseX, int mouseY)
    {
        if (app.selectedPoint < 0 || app.selectedPoint >= static_cast<int>(app.curve.size()))
        {
            return;
        }

        const RECT rect = GetCurveRect();
        mouseX = std::clamp(mouseX, static_cast<int>(rect.left), static_cast<int>(rect.right));
        mouseY = std::clamp(mouseY, static_cast<int>(rect.top), static_cast<int>(rect.bottom));

        float luminance = LuminanceFromCurveX(rect, mouseX);
        const float dilation = DilationFromCurveY(rect, mouseY);

        if (app.selectedPoint > 0)
        {
            luminance = std::max(
                luminance,
                app.curve[static_cast<size_t>(app.selectedPoint - 1)].luminance + kCurvePointMinGap);
        }

        if (app.selectedPoint + 1 < static_cast<int>(app.curve.size()))
        {
            luminance = std::min(
                luminance,
                app.curve[static_cast<size_t>(app.selectedPoint + 1)].luminance - kCurvePointMinGap);
        }

        app.curve[static_cast<size_t>(app.selectedPoint)] = {
            std::clamp(luminance, kCurveMinLuminance, kCurveMaxLuminance),
            dilation
        };

        UpdateCurveList(app);
        RefreshAfterCurveChange(app, false);
    }

    void CreateUi(HWND hwnd, AppState& app)
    {
        auto addLabel = [hwnd](int x, int y, int w, int h, const wchar_t* text)
            {
                CreateWindowW(
                    L"STATIC",
                    text,
                    WS_CHILD | WS_VISIBLE,
                    x,
                    y,
                    w,
                    h,
                    hwnd,
                    nullptr,
                    nullptr,
                    nullptr);
            };

        addLabel(20, 20, 80, 20, L"IP:");
        app.ipEdit = CreateWindowW(
            L"EDIT", L"127.0.0.1",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            90, 18, 190, 24,
            hwnd, reinterpret_cast<HMENU>(IDC_IP), nullptr, nullptr);

        addLabel(300, 20, 50, 20, L"Port:");
        app.portEdit = CreateWindowW(
            L"EDIT", L"9000",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            350, 18, 90, 24,
            hwnd, reinterpret_cast<HMENU>(IDC_PORT), nullptr, nullptr);

        addLabel(460, 20, 75, 20, L"Rate Hz:");
        app.rateEdit = CreateWindowW(
            L"EDIT", L"10",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            535, 18, 70, 24,
            hwnd, reinterpret_cast<HMENU>(IDC_RATE), nullptr, nullptr);

        CreateWindowW(
            L"BUTTON", L"Apply",
            WS_CHILD | WS_VISIBLE,
            650, 17, 90, 27,
            hwnd, reinterpret_cast<HMENU>(IDC_APPLY), nullptr, nullptr);

        CreateWindowW(
            L"BUTTON", L"Start",
            WS_CHILD | WS_VISIBLE,
            750, 17, 90, 27,
            hwnd, reinterpret_cast<HMENU>(IDC_START), nullptr, nullptr);

        CreateWindowW(
            L"BUTTON", L"Stop",
            WS_CHILD | WS_VISIBLE,
            850, 17, 90, 27,
            hwnd, reinterpret_cast<HMENU>(IDC_STOP), nullptr, nullptr);

        addLabel(20, 58, 75, 20, L"OSC Path:");
        app.pathEdit = CreateWindowW(
            L"EDIT", L"/avatar/parameters/FT/v2/PupilDilation",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            90, 56, 850, 24,
            hwnd, reinterpret_cast<HMENU>(IDC_OSC_PATH), nullptr, nullptr);

        app.statusLabel = CreateWindowW(
            L"STATIC", L"Ready.",
            WS_CHILD | WS_VISIBLE,
            20, 95, 950, 22,
            hwnd, reinterpret_cast<HMENU>(IDC_STATUS), nullptr, nullptr);

        app.metricsLabel = CreateWindowW(
            L"STATIC", L"Luminance: 0.000000 | Dilation: 0.000 | Rate: 10 Hz",
            WS_CHILD | WS_VISIBLE,
            20, 120, 950, 22,
            hwnd, reinterpret_cast<HMENU>(IDC_METRICS), nullptr, nullptr);

        addLabel(745, 180, 220, 20, L"Curve points");
        app.curveList = CreateWindowExW(
            WS_EX_CLIENTEDGE,
            L"LISTBOX",
            L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY,
            745, 205, 225, 185,
            hwnd, reinterpret_cast<HMENU>(IDC_CURVE_LIST), nullptr, nullptr);

        addLabel(745, 405, 100, 20, L"Luminance:");
        app.pointLuminanceEdit = CreateWindowW(
            L"EDIT", L"0.001000",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            845, 402, 125, 24,
            hwnd, reinterpret_cast<HMENU>(IDC_POINT_LUMINANCE), nullptr, nullptr);

        addLabel(745, 440, 100, 20, L"Dilation:");
        app.pointDilationEdit = CreateWindowW(
            L"EDIT", L"1.000000",
            WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            845, 437, 125, 24,
            hwnd, reinterpret_cast<HMENU>(IDC_POINT_DILATION), nullptr, nullptr);

        CreateWindowW(
            L"BUTTON", L"Apply point",
            WS_CHILD | WS_VISIBLE,
            745, 475, 225, 28,
            hwnd, reinterpret_cast<HMENU>(IDC_POINT_APPLY), nullptr, nullptr);

        CreateWindowW(
            L"BUTTON", L"Add point",
            WS_CHILD | WS_VISIBLE,
            745, 510, 108, 28,
            hwnd, reinterpret_cast<HMENU>(IDC_POINT_ADD), nullptr, nullptr);

        CreateWindowW(
            L"BUTTON", L"Delete point",
            WS_CHILD | WS_VISIBLE,
            862, 510, 108, 28,
            hwnd, reinterpret_cast<HMENU>(IDC_POINT_DELETE), nullptr, nullptr);

        CreateWindowW(
            L"BUTTON", L"Reset curve",
            WS_CHILD | WS_VISIBLE,
            745, 545, 225, 28,
            hwnd, reinterpret_cast<HMENU>(IDC_CURVE_RESET), nullptr, nullptr);

        addLabel(745, 580, 225, 35, L"Drag a point. Double-click to add.\nRight-click a point to delete.");
    }

    LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* app = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        switch (message)
        {
        case WM_CREATE:
        {
            auto* state = new AppState{};
            state->window = hwnd;
            state->dilationHistory.reserve(kHistorySize);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));

            CreateUi(hwnd, *state);
            LoadSettings(*state);
            ApplyStateToUi(*state);
            ReadConfigFromUi(*state);
            UpdateMetrics(*state);
            SetTimer(hwnd, kTimerId, kIdlePollMs, nullptr);
            return 0;
        }

        case WM_COMMAND:
            if (!app)
            {
                return 0;
            }

            switch (LOWORD(wParam))
            {
            case IDC_APPLY:
                if (ReadConfigFromUi(*app) && InitializeOsc(*app))
                {
                    SaveSettings(*app);
                    SetStatus(*app, L"Configuration applied.");
                    const UINT intervalMs = app->running
                        ? static_cast<UINT>(1000 / std::max(1, app->sampleRateHz))
                        : kIdlePollMs;
                    SetTimer(hwnd, kTimerId, intervalMs, nullptr);
                    OnSample(*app);
                }
                break;

            case IDC_START:
                if (ReadConfigFromUi(*app) && InitializeOsc(*app))
                {
                    app->running = true;
                    SaveSettings(*app);
                    const UINT intervalMs = static_cast<UINT>(1000 / std::max(1, app->sampleRateHz));
                    SetTimer(hwnd, kTimerId, intervalMs, nullptr);
                    OnSample(*app);
                }
                break;

            case IDC_STOP:
                app->running = false;
                SetTimer(hwnd, kTimerId, kIdlePollMs, nullptr);
                OnSample(*app);
                break;

            case IDC_CURVE_LIST:
                if (HIWORD(wParam) == LBN_SELCHANGE)
                {
                    const LRESULT selected = SendMessageW(app->curveList, LB_GETCURSEL, 0, 0);
                    if (selected != LB_ERR)
                    {
                        app->selectedPoint = static_cast<int>(selected);
                        UpdatePointEditorUi(*app);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
                break;

            case IDC_POINT_APPLY:
                ApplySelectedPointFromUi(*app);
                break;

            case IDC_POINT_ADD:
                AddAutomaticCurvePoint(*app);
                break;

            case IDC_POINT_DELETE:
                DeleteSelectedCurvePoint(*app);
                break;

            case IDC_CURVE_RESET:
                ResetCurve(*app);
                break;

            default:
                break;
            }
            return 0;

        case WM_TIMER:
            if (app && wParam == kTimerId)
            {
                OnSample(*app);
            }
            return 0;

        case WM_LBUTTONDOWN:
            if (app)
            {
                const int mouseX = GET_X_LPARAM(lParam);
                const int mouseY = GET_Y_LPARAM(lParam);
                const RECT rect = GetCurveRect();

                if (PtInRect(&rect, POINT{ mouseX, mouseY }))
                {
                    const int hit = HitTestCurvePoint(*app, mouseX, mouseY);
                    if (hit >= 0)
                    {
                        app->selectedPoint = hit;
                        app->draggingPoint = true;
                        SetCapture(hwnd);
                        UpdateCurveList(*app);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
            }
            return 0;

        case WM_MOUSEMOVE:
            if (app && app->draggingPoint && (wParam & MK_LBUTTON) != 0)
            {
                MoveSelectedPoint(*app, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            }
            return 0;

        case WM_LBUTTONUP:
            if (app && app->draggingPoint)
            {
                app->draggingPoint = false;
                ReleaseCapture();
                SaveSettings(*app);
                RefreshAfterCurveChange(*app, true);
                SetStatus(*app, L"Curve point moved.");
            }
            return 0;

        case WM_LBUTTONDBLCLK:
            if (app)
            {
                const int mouseX = GET_X_LPARAM(lParam);
                const int mouseY = GET_Y_LPARAM(lParam);
                const RECT rect = GetCurveRect();
                if (PtInRect(&rect, POINT{ mouseX, mouseY }))
                {
                    AddCurvePoint(
                        *app,
                        LuminanceFromCurveX(rect, mouseX),
                        DilationFromCurveY(rect, mouseY));
                }
            }
            return 0;

        case WM_RBUTTONDOWN:
            if (app)
            {
                const int hit = HitTestCurvePoint(*app, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                if (hit >= 0)
                {
                    app->selectedPoint = hit;
                    UpdateCurveList(*app);
                    DeleteSelectedCurvePoint(*app);
                }
            }
            return 0;

        case WM_PAINT:
            if (app)
            {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                DrawGraphs(*app, hdc);
                EndPaint(hwnd, &ps);
            }
            return 0;

        case WM_DESTROY:
            if (app)
            {
                ReadConfigFromUi(*app);
                SaveSettings(*app);
                app->running = false;
                KillTimer(hwnd, kTimerId);

                if (app->socketFd != INVALID_SOCKET)
                {
                    closesocket(app->socketFd);
                    app->socketFd = INVALID_SOCKET;
                }

                delete app;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }

            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCmd)
{
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"VrchatEyeDilationWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);

    if (!RegisterClassW(&wc))
    {
        return 1;
    }

    WSADATA wsaData{};
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
    {
        return 1;
    }

    HWND hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"Eye Dilation OSC - Curve Editor",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        1010,
        790,
        nullptr,
        nullptr,
        instance,
        nullptr);

    if (!hwnd)
    {
        WSACleanup();
        return 1;
    }

    ShowWindow(hwnd, showCmd);
    UpdateWindow(hwnd);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0))
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    WSACleanup();
    return 0;
}
