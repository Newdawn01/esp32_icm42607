@echo off
chcp 65001 >nul
echo ========================================
echo   Vibe Gateway - Build exe
echo ========================================

echo.
echo [1/3] Installing dependencies...
pip install -r requirements.txt
pip install pyinstaller

echo.
echo [2/3] Building...
pyinstaller --onefile --windowed --name "vibe-gateway" --add-data "index.html;." gateway.py

echo.
echo [3/3] Done!
echo.
echo exe location: dist\vibe-gateway.exe
echo.
echo Double click to run, system tray icon will appear
echo.
pause
