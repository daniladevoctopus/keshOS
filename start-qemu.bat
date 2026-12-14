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
pushd "%~dp0" || exit /b 1

for %%I in (keshOS.iso keshOS.vhd Storage.vhd) do (
    if not exist "%%I" (
        echo Missing image: %%I
        popd
        pause
        exit /b 1
    )
)

wsl.exe -d Ubuntu-24.04 --exec env PULSE_SERVER=unix:/mnt/wslg/PulseServer ^
    qemu-system-x86_64 -name "keshOS Cookie" -machine pc,accel=kvm:tcg,pcspk-audiodev=snd0 ^
    -cpu max -m 3072M -smp 2 -display gtk,gl=off -serial stdio ^
    -cdrom keshOS.iso -boot d ^
    -drive file=keshOS.vhd,format=vpc,if=ide,index=0 ^
    -drive file=Storage.vhd,format=vpc,if=ide,index=1,snapshot=on ^
    -audiodev pa,id=snd0 -device sb16,audiodev=snd0 ^
    -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 -device e1000,netdev=net0 ^
    -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0

set "result=%errorlevel%"
popd
if not "%result%"=="0" pause
exit /b %result%

@rem ──────────────────────────────────────────────
@rem End of file
@rem
@rem Developed by Danila_Dev13
@rem SneakDeak Technologies, 2026
@rem ──────────────────────────────────────────────
