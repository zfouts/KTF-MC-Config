#include "SerialPort.h"

CSerialPort::CSerialPort()
    : m_hComm(INVALID_HANDLE_VALUE), m_notifyWnd(nullptr),
      m_hThread(nullptr), m_hStopEvent(nullptr)
{
}

CSerialPort::~CSerialPort()
{
    Close();
}

std::vector<std::wstring> CSerialPort::EnumeratePorts()
{
    std::vector<std::wstring> ports;
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM",
                       0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        WCHAR valueName[256];
        BYTE  data[256];
        DWORD index = 0;

        for (;;)
        {
            DWORD valueNameSize = 256;
            DWORD dataSize = sizeof(data);
            DWORD type = 0;

            LONG result = RegEnumValueW(hKey, index, valueName, &valueNameSize,
                                         nullptr, &type, data, &dataSize);
            if (result != ERROR_SUCCESS)
                break;

            if (type == REG_SZ)
                ports.push_back(std::wstring(reinterpret_cast<wchar_t*>(data)));

            index++;
        }
        RegCloseKey(hKey);
    }
    return ports;
}

bool CSerialPort::Open(HWND notifyWnd, const std::wstring& portName, DWORD baud,
                        BYTE dataBits, BYTE parity, BYTE stopBits)
{
    Close();

    // "\\\\.\\" prefix is required for COM10 and above, and harmless for COM1-9.
    std::wstring fullName = L"\\\\.\\" + portName;

    m_hComm = CreateFileW(fullName.c_str(), GENERIC_READ | GENERIC_WRITE,
                           0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (m_hComm == INVALID_HANDLE_VALUE)
        return false;

    DCB dcb = { 0 };
    dcb.DCBlength = sizeof(DCB);
    if (!GetCommState(m_hComm, &dcb))
    {
        Close();
        return false;
    }
    dcb.BaudRate = baud;
    dcb.ByteSize = dataBits;
    dcb.Parity   = parity;
    dcb.StopBits = stopBits;
    dcb.fBinary  = TRUE;
    dcb.fParity  = (parity != NOPARITY);

    if (!SetCommState(m_hComm, &dcb))
    {
        Close();
        return false;
    }

    // ReadTotalTimeoutMultiplier is deliberately 0 here: with a nonzero
    // multiplier, the total read timeout is (Multiplier * bytes requested)
    // + Constant, which for a 256-byte read balloons to several seconds -
    // that was the actual cause of the earlier long pauses and the
    // "(Not Responding)" title. With Multiplier=0, an idle ReadFile call
    // is capped at a flat ReadTotalTimeoutConstant instead, so the reader
    // thread loop always checks the stop event at least that often.
    COMMTIMEOUTS timeouts = { 0 };
    timeouts.ReadIntervalTimeout         = 50;
    timeouts.ReadTotalTimeoutConstant    = 100;
    timeouts.ReadTotalTimeoutMultiplier  = 0;
    timeouts.WriteTotalTimeoutConstant   = 50;
    timeouts.WriteTotalTimeoutMultiplier = 2;
    SetCommTimeouts(m_hComm, &timeouts);

    SetupComm(m_hComm, 4096, 4096);
    PurgeComm(m_hComm, PURGE_RXCLEAR | PURGE_TXCLEAR);

    m_notifyWnd  = notifyWnd;
    m_hStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_hThread    = CreateThread(nullptr, 0, ReaderThreadProc, this, 0, nullptr);

    return true;
}

void CSerialPort::Close()
{
    if (m_hStopEvent)
        SetEvent(m_hStopEvent);

    if (m_hThread)
    {
        // With ReadTotalTimeoutConstant capped at 100ms, the reader thread
        // checks the stop event roughly every 100ms, so it should exit
        // almost immediately - 500ms here is just a generous safety cap,
        // not something we expect to actually hit.
        WaitForSingleObject(m_hThread, 500);
        CloseHandle(m_hThread);
        m_hThread = nullptr;
    }
    if (m_hStopEvent)
    {
        CloseHandle(m_hStopEvent);
        m_hStopEvent = nullptr;
    }
    if (m_hComm != INVALID_HANDLE_VALUE)
    {
        CloseHandle(m_hComm);
        m_hComm = INVALID_HANDLE_VALUE;
    }
}

bool CSerialPort::WriteLine(const std::string& text)
{
    if (m_hComm == INVALID_HANDLE_VALUE)
        return false;

    std::string line = text + "\r\n";
    DWORD written = 0;
    return WriteFile(m_hComm, line.c_str(), (DWORD)line.size(), &written, nullptr)
           && written == line.size();
}

DWORD WINAPI CSerialPort::ReaderThreadProc(LPVOID param)
{
    reinterpret_cast<CSerialPort*>(param)->ReaderThread();
    return 0;
}

void CSerialPort::ReaderThread()
{
    std::string buffer;
    char chunk[256];

    while (WaitForSingleObject(m_hStopEvent, 0) != WAIT_OBJECT_0)
    {
        DWORD bytesRead = 0;
        BOOL ok = ReadFile(m_hComm, chunk, sizeof(chunk), &bytesRead, nullptr);

        if (!ok)
        {
            DWORD err = GetLastError();
            PostMessage(m_notifyWnd, WM_SERIAL_ERROR, (WPARAM)err, 0);
            break;
        }

        if (bytesRead == 0)
            continue; // read timed out with nothing arriving - normal, keep polling

        buffer.append(chunk, bytesRead);

        size_t pos;
        while ((pos = buffer.find('\n')) != std::string::npos)
        {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();

            if (!line.empty())
            {
                std::string* pLine = new std::string(line);
                PostMessage(m_notifyWnd, WM_SERIAL_LINE, 0, (LPARAM)pLine);
            }
        }
    }
}
