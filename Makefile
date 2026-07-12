# Build with MinGW-w64 (native on Windows, or cross-compiling from Linux/WSL
# with the x86_64-w64-mingw32-g++ / i686-w64-mingw32-g++ toolchain).
#
# Native Windows (MSYS2 MinGW64 shell, or a standalone MinGW-w64 install):
#   make
#
# Cross-compiling from Linux:
#   make CXX=x86_64-w64-mingw32-g++ WINDRES=x86_64-w64-mingw32-windres
#
# For a 32-bit build (only matters if you need to run on 32-bit Windows 7):
#   make CXX=i686-w64-mingw32-g++ WINDRES=i686-w64-mingw32-windres

CXX      := g++
WINDRES  := windres

CXXFLAGS := -O2 -Wall -std=c++17 -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE
LDFLAGS  := -municode -mwindows -static -static-libgcc -static-libstdc++
LDLIBS   := -lcomctl32 -lgdi32 -luser32 -ladvapi32 -lkernel32 -lshell32

TARGET   := KTF-MC-Config.exe
SOURCES  := main.cpp SerialPort.cpp
OBJECTS  := $(SOURCES:.cpp=.o) app_res.o

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LDLIBS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

app_res.o: app.rc resource.h app.manifest app.ico
	$(WINDRES) app.rc -O coff -o app_res.o

clean:
	rm -f *.o $(TARGET)

.PHONY: all clean
