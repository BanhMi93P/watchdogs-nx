@echo off
cd /d "%~dp0"
copy /Y "%~dp0renut_pc.toml" "%~dp0app\out\pc\renut.toml" >nul
app\out\pc\renut.exe --game_data_root="G:/!Project/!port/Watch Dogs/disc2" --update_data_root="G:/!Project/!port/Watch Dogs/dlc-update/update" --user_data_root="G:/!Project/!port/Watch Dogs/watchdogs-nx/out/pc_user" %*
