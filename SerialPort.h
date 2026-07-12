#pragma once
#include <windows.h>
#include <string>
#include <vector>

// Posted to the owning window whenever a complete line has been received.
// wParam = unused, lParam = pointer to a new'd std::string containing the line
// (CRLF stripped). The receiver takes ownership and must `delete` the pointer.
#define WM_SERIAL_LINE      (WM_APP + 100)

// Posted if the read thread hits a hard error (e.g. device unplugged).
// wParam = the Win32 error code from GetLastError().
#define WM_SERIAL_ERROR     (WM_APP + 101)

// Wraps a Win32 COM port: opening/closing, line-based writes, and a
// background thread that reads bytes and reassembles them into lines.
// Uses plain synchronous ReadFile with short COMMTIMEOUTS (rather than
// overlapped I/O) - simpler and easier to reason about correctly, at the
// cost of the reader thread only noticing a stop request once its current
// (short, bounded) read call returns.
class CSerialPort
{
public:
    CSerialPort();
    ~CSerialPort();

    // portName is e.g. L"COM3". notifyWnd receives WM_SERIAL_LINE / WM_SERIAL_ERROR.
    bool Open(HWND notifyWnd, const std::wstring& portName, DWORD baud = 115200,
              BYTE dataBits = 8, BYTE parity = NOPARITY, BYTE stopBits = ONESTOPBIT);

    void Close();
    bool IsOpen() const { return m_hComm != INVALID_HANDLE_VALUE; }

    // Appends "\r\n" automatically before sending.
    bool WriteLine(const std::string& text);

    // Lists COM ports currently present on the system (e.g. L"COM3", L"COM7").
    static std::vector<std::wstring> EnumeratePorts();

private:
    static DWORD WINAPI ReaderThreadProc(LPVOID param);
    void ReaderThread();

    HANDLE m_hComm;
    HWND   m_notifyWnd;
    HANDLE m_hThread;
    HANDLE m_hStopEvent;
};
