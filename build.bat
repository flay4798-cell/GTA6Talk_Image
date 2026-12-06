@echo off
rem Сборка RobberyBlipLoader.asi (64-бит). Запускать из "x64 Native Tools Command Prompt for VS" (Visual Studio 2019/2022, компонент C++).
cl /nologo /O2 /EHsc /LD /std:c++17 src\RobberyBlipLoader.cpp /Fe:RobberyBlipLoader.asi /link /DLL d3d11.lib windowscodecs.lib ole32.lib uuid.lib
if errorlevel 1 (echo ОШИБКА СБОРКИ & exit /b 1)
echo Готово: RobberyBlipLoader.asi
rem Вариант для MinGW-w64 (из MSYS2):
rem x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static-libgcc -static-libstdc++ -o RobberyBlipLoader.asi src/RobberyBlipLoader.cpp -ld3d11 -lwindowscodecs -lole32 -luuid
