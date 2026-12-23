# Grava o firmware compilado pelo Wi-Fi: python -m platformio run && python atualizar.py [IP]
import pathlib, re, subprocess, sys

here = pathlib.Path(__file__).parent
password = re.search(r'#define OTA_PASSWORD "([^"]+)"', (here / "include/secrets.h").read_text(encoding="utf-8"))[1]
host = sys.argv[1] if len(sys.argv) > 1 else "slider-cam.local"
# A senha vai pela entrada do curl, fora da linha de comando.
r = subprocess.run(["curl", "-sS", "-m", "120", "-K", "-", "-F", "firmware=@.pio/build/esp32dev/firmware.bin",
                    f"http://{host}/atualizar"], input=f'user = "slider:{password}"\n', text=True, cwd=here,
                   capture_output=True)
print(r.stdout or r.stderr)
sys.exit(0 if '"ok":true' in r.stdout else 1)
