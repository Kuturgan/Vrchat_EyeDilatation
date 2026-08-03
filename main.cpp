#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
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

    enum ControlId
    {
        IDC_IP = 1001,
        IDC_PORT,
        IDC_OSC_PATH,
        IDC_RATE,
        IDC_SENSITIVITY,
        IDC_BIAS,
        IDC_LUM_MIN,
        IDC_LUM_MAX,
        IDC_START,
        IDC_STOP,
        IDC_APPLY,
        IDC_STATUS,
        IDC_METRICS,
    };

    struct AppState
    {
        HWND window{};
        HWND ipEdit{};
        HWND portEdit{};
        HWND pathEdit{};
        HWND rateEdit{};
        HWND sensitivityEdit{};
        HWND biasEdit{};
        HWND lumMinEdit{};
        HWND lumMaxEdit{};
        HWND statusLabel{};
        HWND metricsLabel{};

        SOCKET socketFd{ INVALID_SOCKET };
        sockaddr_in targetAddr{};
        bool running{ false };

        std::string ip{ "127.0.0.1" };
        int port{ 9000 };
        std::string oscPath{ "/avatar/parameters/FT/v2/PupilDilation" };
        int sampleRateHz{ 10 };
        float sensitivity{ 1.0F };
        float bias{ 0.12F };
        float luminanceForDilationOne{ 0.10F };
        float luminanceForDilationZero{ 0.45F };

        HWND vrchatWindow{};
        float lastLuminance{ 0.0F };
        float lastDilation{ 0.0F };
        std::vector<float> dilationHistory{};

        std::wstring configPath{};
    };

    std::wstring ToWide(const std::string& value)
    {
        if (value.empty())
        {
            return {};
        }

        const int size = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
        std::wstring out(size > 0 ? size - 1 : 0, L'\0');
        if (size > 1)
        {
            MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, out.data(), size);
        }

        return out;
    }

    std::string ToUtf8(const std::wstring& value)
    {
        if (value.empty())
        {
            return {};
        }

        const int size = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string out(size > 0 ? size - 1 : 0, '\0');
        if (size > 1)
        {
            WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, out.data(), size, nullptr, nullptr);
        }

        return out;
    }

    std::wstring GetControlText(HWND control)
    {
        const int len = GetWindowTextLengthW(control);
        std::wstring text(static_cast<size_t>(len), L'\0');
        if (len > 0)
        {
            GetWindowTextW(control, text.data(), len + 1);
        }

        return text;
    }

    void SetStatus(AppState& app, const std::wstring& text)
    {
        if (app.statusLabel)
        {
            SetWindowTextW(app.statusLabel, text.c_str());
        }
    }

    void ApplyStateToUi(const AppState& app)
    {
        SetWindowTextW(app.ipEdit, ToWide(app.ip).c_str());
        SetWindowTextW(app.pathEdit, ToWide(app.oscPath).c_str());

        wchar_t numericText[64]{};
        swprintf_s(numericText, L"%d", app.port);
        SetWindowTextW(app.portEdit, numericText);
        swprintf_s(numericText, L"%d", app.sampleRateHz);
        SetWindowTextW(app.rateEdit, numericText);
        swprintf_s(numericText, L"%.2f", app.sensitivity);
        SetWindowTextW(app.sensitivityEdit, numericText);
        swprintf_s(numericText, L"%.2f", app.bias);
        SetWindowTextW(app.biasEdit, numericText);
        swprintf_s(numericText, L"%.3f", app.luminanceForDilationOne);
        SetWindowTextW(app.lumMinEdit, numericText);
        swprintf_s(numericText, L"%.3f", app.luminanceForDilationZero);
        SetWindowTextW(app.lumMaxEdit, numericText);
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

    float ReadIniFloat(const std::wstring& path, const wchar_t* key, float fallback)
    {
        wchar_t buffer[64]{};
        swprintf_s(buffer, L"%.6f", fallback);
        GetPrivateProfileStringW(L"Settings", key, buffer, buffer, static_cast<DWORD>(std::size(buffer)), path.c_str());

        wchar_t* end = nullptr;
        const double parsed = std::wcstod(buffer, &end);
        if (end == buffer)
        {
            return fallback;
        }

        return static_cast<float>(parsed);
    }

    void LoadSettings(AppState& app)
    {
        app.configPath = GetConfigPath();

        wchar_t buffer[512]{};
        GetPrivateProfileStringW(L"Settings", L"Ip", ToWide(app.ip).c_str(), buffer, static_cast<DWORD>(std::size(buffer)), app.configPath.c_str());
        app.ip = ToUtf8(buffer);

        GetPrivateProfileStringW(L"Settings", L"OscPath", ToWide(app.oscPath).c_str(), buffer, static_cast<DWORD>(std::size(buffer)), app.configPath.c_str());
        app.oscPath = ToUtf8(buffer);

        app.port = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"Port", app.port, app.configPath.c_str()));
        app.sampleRateHz = static_cast<int>(GetPrivateProfileIntW(L"Settings", L"SampleRateHz", app.sampleRateHz, app.configPath.c_str()));

        app.sensitivity = ReadIniFloat(app.configPath, L"Sensitivity", app.sensitivity);
        app.bias = ReadIniFloat(app.configPath, L"MidBias", app.bias);
        app.luminanceForDilationOne = ReadIniFloat(app.configPath, L"LuminanceForDilationOne", app.luminanceForDilationOne);
        app.luminanceForDilationZero = ReadIniFloat(app.configPath, L"LuminanceForDilationZero", app.luminanceForDilationZero);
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
        swprintf_s(numericText, L"%.6f", app.sensitivity);
        WritePrivateProfileStringW(L"Settings", L"Sensitivity", numericText, app.configPath.c_str());
        swprintf_s(numericText, L"%.6f", app.bias);
        WritePrivateProfileStringW(L"Settings", L"MidBias", numericText, app.configPath.c_str());
        swprintf_s(numericText, L"%.6f", app.luminanceForDilationOne);
        WritePrivateProfileStringW(L"Settings", L"LuminanceForDilationOne", numericText, app.configPath.c_str());
        swprintf_s(numericText, L"%.6f", app.luminanceForDilationZero);
        WritePrivateProfileStringW(L"Settings", L"LuminanceForDilationZero", numericText, app.configPath.c_str());
    }

    bool ReadConfigFromUi(AppState& app)
    {
        app.ip = ToUtf8(GetControlText(app.ipEdit));
        app.oscPath = ToUtf8(GetControlText(app.pathEdit));

        app.port = _wtoi(GetControlText(app.portEdit).c_str());
        app.sampleRateHz = _wtoi(GetControlText(app.rateEdit).c_str());

        app.sensitivity = static_cast<float>(_wtof(GetControlText(app.sensitivityEdit).c_str()));
        app.bias = static_cast<float>(_wtof(GetControlText(app.biasEdit).c_str()));
        app.luminanceForDilationOne = static_cast<float>(_wtof(GetControlText(app.lumMinEdit).c_str()));
        app.luminanceForDilationZero = static_cast<float>(_wtof(GetControlText(app.lumMaxEdit).c_str()));

        app.sampleRateHz = std::clamp(app.sampleRateHz, 1, 120);
        app.port = std::clamp(app.port, 1, 65535);
        app.sensitivity = std::clamp(app.sensitivity, 0.05F, 20.0F);
        app.bias = std::clamp(app.bias, 0.0F, 0.95F);
        app.luminanceForDilationOne = std::clamp(app.luminanceForDilationOne, 0.0F, 1.0F);
        app.luminanceForDilationZero = std::clamp(app.luminanceForDilationZero, 0.0F, 1.0F);
        if (app.luminanceForDilationZero <= app.luminanceForDilationOne + 0.001F)
        {
            app.luminanceForDilationZero = std::min(1.0F, app.luminanceForDilationOne + 0.001F);
        }

        if (app.ip.empty() || app.oscPath.empty())
        {
            SetStatus(app, L"IP or OSC path is empty.");
            return false;
        }

        ApplyStateToUi(app);

        return true;
    }

    void DrawGraph(const AppState& app, HDC hdc)
    {
        RECT graphRect{ 20, 230, 760, 460 };
        FillRect(hdc, &graphRect, reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

        HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(50, 50, 50));
        HGDIOBJ oldPen = SelectObject(hdc, gridPen);
        for (int i = 1; i < 5; ++i)
        {
            const int y = graphRect.top + ((graphRect.bottom - graphRect.top) * i) / 5;
            MoveToEx(hdc, graphRect.left, y, nullptr);
            LineTo(hdc, graphRect.right, y);
        }

        if (app.dilationHistory.size() > 1)
        {
            HPEN valuePen = CreatePen(PS_SOLID, 2, RGB(0, 220, 120));
            SelectObject(hdc, valuePen);

            const int width = graphRect.right - graphRect.left;
            const int height = graphRect.bottom - graphRect.top;
            for (size_t i = 1; i < app.dilationHistory.size(); ++i)
            {
                const int x0 = graphRect.left + static_cast<int>((i - 1) * width / static_cast<int>(kHistorySize - 1));
                const int x1 = graphRect.left + static_cast<int>(i * width / static_cast<int>(kHistorySize - 1));
                const int y0 = graphRect.bottom - static_cast<int>(app.dilationHistory[i - 1] * height);
                const int y1 = graphRect.bottom - static_cast<int>(app.dilationHistory[i] * height);

                MoveToEx(hdc, x0, y0, nullptr);
                LineTo(hdc, x1, y1);
            }

            SelectObject(hdc, oldPen);
            DeleteObject(valuePen);
        }

        SelectObject(hdc, oldPen);
        DeleteObject(gridPen);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(230, 230, 230));
        TextOutW(hdc, graphRect.left, graphRect.top - 20, L"Dilation output (0..1)", 22);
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
            SetStatus(app, L"Invalid IP address.");
            return false;
        }

        app.targetAddr = addr;
        return true;
    }

    bool ContainsCaseInsensitive(const std::wstring& text, const std::wstring& needle)
    {
        if (needle.empty() || text.size() < needle.size())
        {
            return false;
        }

        auto cmp = [](wchar_t a, wchar_t b) { return std::towlower(a) == std::towlower(b); };
        return std::search(text.begin(), text.end(), needle.begin(), needle.end(), cmp) != text.end();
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
                if (!IsWindowVisible(hwnd))
                {
                    return TRUE;
                }

                if (!IsVrChatWindow(hwnd, ctx->selfWindow))
                {
                    return TRUE;
                }

                ctx->found = hwnd;
                return FALSE;
            },
            reinterpret_cast<LPARAM>(&context));

        return context.found;
    }

    float Clamp01(float value)
    {
        return std::clamp(value, 0.0F, 1.0F);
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
            if (GetDIBits(sampleDc, sampleBitmap, 0, static_cast<UINT>(sampleHeight), pixels.data(), &bmi, DIB_RGB_COLORS) != 0)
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

    float ComputeDilation(const AppState& app, float luminance)
    {
        const float light = Clamp01(luminance);
        const float minL = app.luminanceForDilationOne;
        const float maxL = std::max(app.luminanceForDilationZero, minL + 0.001F);

        float t = Clamp01((light - minL) / (maxL - minL));
        t = Clamp01((t - app.bias) / (1.0F - app.bias + 0.0001F));

        const float curvePower = std::clamp(app.sensitivity, 0.05F, 20.0F);
        const float contraction = std::pow(t, curvePower);
        const float dilation = 1.0F - contraction;
        return Clamp01(dilation);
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
        wchar_t buffer[256]{};
        swprintf_s(buffer, L"Luminance: %.3f | Dilation: %.3f | Rate: %d Hz", app.lastLuminance, app.lastDilation, app.sampleRateHz);
        SetWindowTextW(app.metricsLabel, buffer);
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

    void CreateUi(HWND hwnd, AppState& app)
    {
        auto addLabel = [hwnd](int x, int y, int w, int h, const wchar_t* txt) {
            CreateWindowW(L"STATIC", txt, WS_CHILD | WS_VISIBLE, x, y, w, h, hwnd, nullptr, nullptr, nullptr);
        };

        addLabel(20, 20, 90, 20, L"IP:");
        app.ipEdit = CreateWindowW(L"EDIT", L"127.0.0.1", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            110, 18, 180, 24, hwnd, reinterpret_cast<HMENU>(IDC_IP), nullptr, nullptr);

        addLabel(310, 20, 50, 20, L"Port:");
        app.portEdit = CreateWindowW(L"EDIT", L"9000", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            360, 18, 90, 24, hwnd, reinterpret_cast<HMENU>(IDC_PORT), nullptr, nullptr);

        addLabel(470, 20, 80, 20, L"Rate Hz:");
        app.rateEdit = CreateWindowW(L"EDIT", L"10", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            550, 18, 70, 24, hwnd, reinterpret_cast<HMENU>(IDC_RATE), nullptr, nullptr);

        addLabel(20, 58, 90, 20, L"OSC Path:");
        app.pathEdit = CreateWindowW(L"EDIT", L"/avatar/parameters/FT/v2/PupilDilation", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            110, 56, 510, 24, hwnd, reinterpret_cast<HMENU>(IDC_OSC_PATH), nullptr, nullptr);

        addLabel(20, 96, 90, 20, L"Sensitivity:");
        app.sensitivityEdit = CreateWindowW(L"EDIT", L"1.0", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            110, 94, 90, 24, hwnd, reinterpret_cast<HMENU>(IDC_SENSITIVITY), nullptr, nullptr);

        addLabel(220, 96, 140, 20, L"Mid Bias (0..0.95):");
        app.biasEdit = CreateWindowW(L"EDIT", L"0.12", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            360, 94, 90, 24, hwnd, reinterpret_cast<HMENU>(IDC_BIAS), nullptr, nullptr);

        CreateWindowW(L"BUTTON", L"Apply", WS_CHILD | WS_VISIBLE,
            470, 94, 70, 26, hwnd, reinterpret_cast<HMENU>(IDC_APPLY), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Start", WS_CHILD | WS_VISIBLE,
            550, 94, 70, 26, hwnd, reinterpret_cast<HMENU>(IDC_START), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Stop", WS_CHILD | WS_VISIBLE,
            630, 94, 70, 26, hwnd, reinterpret_cast<HMENU>(IDC_STOP), nullptr, nullptr);

        addLabel(20, 130, 130, 20, L"Lum for Dil=1:");
        app.lumMinEdit = CreateWindowW(L"EDIT", L"0.100", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            150, 128, 80, 24, hwnd, reinterpret_cast<HMENU>(IDC_LUM_MIN), nullptr, nullptr);

        addLabel(250, 130, 130, 20, L"Lum for Dil=0:");
        app.lumMaxEdit = CreateWindowW(L"EDIT", L"0.450", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
            380, 128, 80, 24, hwnd, reinterpret_cast<HMENU>(IDC_LUM_MAX), nullptr, nullptr);

        app.statusLabel = CreateWindowW(L"STATIC", L"Ready.", WS_CHILD | WS_VISIBLE,
            20, 164, 730, 22, hwnd, reinterpret_cast<HMENU>(IDC_STATUS), nullptr, nullptr);
        app.metricsLabel = CreateWindowW(L"STATIC", L"Luminance: 0.000 | Dilation: 0.000 | Rate: 10 Hz", WS_CHILD | WS_VISIBLE,
            20, 190, 730, 22, hwnd, reinterpret_cast<HMENU>(IDC_METRICS), nullptr, nullptr);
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
                    if (app->running)
                    {
                        const UINT intervalMs = static_cast<UINT>(1000 / std::max(1, app->sampleRateHz));
                        SetTimer(hwnd, kTimerId, intervalMs, nullptr);
                    }
                    else
                    {
                        SetTimer(hwnd, kTimerId, kIdlePollMs, nullptr);
                    }
                    OnSample(*app);
                }
                break;
            case IDC_START:
                if (ReadConfigFromUi(*app) && InitializeOsc(*app))
                {
                    app->running = true;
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

        case WM_PAINT:
            if (app)
            {
                PAINTSTRUCT ps{};
                HDC hdc = BeginPaint(hwnd, &ps);
                DrawGraph(*app, hdc);
                EndPaint(hwnd, &ps);
            }
            return 0;

        case WM_DESTROY:
            if (app)
            {
                if (ReadConfigFromUi(*app))
                {
                    SaveSettings(*app);
                }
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
        L"Eye Dilation OSC",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        800,
        540,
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
