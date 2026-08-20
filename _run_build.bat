@echo off
set IDF_PATH=E:\Espressif\frameworks\esp-idf-v5.5.4
set IDF_TOOLS_PATH=E:\Espressif
call E:\Espressif\idf_cmd_init.bat > nul 2>&1
cd /d C:\Users\1\Desktop\ESP\labguardian_p4
idf.py build
