@rem keshOS — Cookie
@rem ──────────────────────────────────────────────
@rem Author: Danila_Dev13
@rem Email: dansensey13@gmail.com
@rem Contact: daniladev13@gmail.com
@rem
@rem Copyright (c) 2026 SneakDeak Technologies
@rem ──────────────────────────────────────────────

@echo off
setlocal
wsl.exe -d Ubuntu-24.04 --cd "%~dp0" --exec bash ./boot/go-go/run.sh
set "result=%errorlevel%"
if not "%result%"=="0" pause
exit /b %result%

@rem ──────────────────────────────────────────────
@rem End of file
@rem
@rem Developed by Danila_Dev13
@rem SneakDeak Technologies, 2026
@rem ──────────────────────────────────────────────
