# SMKOrgan — Giubiasco (Mascioni 2008) for M-VAVE SMK-37 Pro

<p align="center">
  <img src="docs/screenshots/screen_splash.png" width="220" alt="SMKOrgan Splash Screen" />
  <img src="docs/screenshots/screen_home.png" width="220" alt="SMKOrgan Giubiasco 22-Stop Console" />
  <img src="docs/screenshots/screen_stops.png" width="220" alt="SMKOrgan Stops & Couplers Screen" />
</p>

Firmware nativo bare-metal e simulador interativo de navegador (WebAssembly + WebAudio + WebMIDI) para transformar o **M-VAVE SMK-37 Pro** em um **órgão de tubos autônomo** inspirado no órgão **Mascioni (2008)** da *Chiesa Santa Maria Assunta* em **Giubiasco, Suíça** — permitindo tocar sem computador, com todos os **22 registros**, acoplamentos, *Tremolo*, *Zimbelstern*, temperamento **Tartini-Vallotti** e reverb de igreja em tempo real.

> **Base de hardware:** construído sobre a camada bare-metal open-source do SMK-37 Pro (GPL-3.0) de [OrganVave](https://github.com/ruppert/organvave), [Felucca](https://github.com/hugelton/Felucca) e [fm1-to-smk37](https://github.com/genkigenki/fm1-to-smk37), preservando integralmente as proteções de flash de fábrica (`USRTRIM`, `BTIF`, `USR` para rollback ao firmware original). Veja [CREDITS.md](CREDITS.md) e [LICENSE](LICENSE).

---

## Destaques Técnicos

* **Disposição completa do Giubiasco (22 registros + 6 acessórios):**
  * **II. Grande Organo (10):** *Principale 8'*, *Viola da Gamba 8'*, *Flauto a camino 8'*, *Voce umana 8'* (celeste), *Ottava 4'*, *Flauto conico 4'*, *Quintadecima 2'*, *Cornetto 2-2/3'* (a partir de c¹), *Ripieno 4 file 1-1/3'* (quebras italianas), *Violoncello 8'*.
  * **I. Positivo Tergale (8):** *Bordone 8'*, *Flauto 4'*, *Quinta 2-2/3'*, *Principale 2'*, *Terza 1-3/5'*, *Larigot 1-1/3'*, *Cimbalo 2 file 1'*, *Regale 8'*.
  * **Pedale (4):** *Subbasso 16'*, *Flauto 8'*, *Ottava 4'*, *Contro Fagotto 16'*.
  * **Acoplamentos e Acessórios:** `I al II`, `I al Pedale`, `II al Pedale`, `Tremolo` (Positivo), `Zimbelstern` (sinos metálicos) e `TUTTI` (*Organo Pleno*).
* **Extração Espectral Híbrida (`tools/extract_giubiasco.py`):** analisa diretamente sua pasta local do sample set **Giubiasco (GrandOrgue)** (`.organ` + `.wav`/`.wv`) para extrair 32 harmônicos × 10 zonas de meia-oitava por registro (~7 KB de Flash!), volumes relativos de entonação, *chiff* de ataque e batimento real da *Voce umana 8'*. Também embute um modelo acústico Mascioni 2008 pronto para uso imediato.
* **Motor DSP Real-Time a 44,1 kHz Estéreo (`firmware/src/eng_organ.c`):** 24 vozes polifônicas, wavetables compostas bandlimited com double-buffering (troca de registros sem cliques e custo O(1) por nota mesmo em *Tutti*), sopro/*chiff* de ataque, *windchest sag*, caixa expressiva (*Swell* com filtro acústico), estéreo C/C# e reverb Hall FDN estéreo de 8 linhas.
* **Orçamento real validado no chip JieLi AC791N (`pi32v2`):**
  * Flash: **~283 KB** / 581 KB (~298 KB livres)
  * RAM `.data+.bss`: **~47 KB** / 72 KB | `.pool`: **~321 KB** / 360 KB

---

## Como Rodar em Outra Máquina (Quick Start)

### 1. Clonar com submódulo
```bash
git clone --recurse-submodules https://github.com/leitaonerd/SMKOrgan.git
cd SMKOrgan
```

### 2. Compilar e abrir o Simulador no Navegador (Windows)
Pré-requisitos: Python 3.10+ (`numpy`, `scipy`, `pillow`, `fonttools`), Node.js e Emscripten (`emsdk`).
```powershell
powershell -ExecutionPolicy Bypass -File tools\build_sim.ps1
python -m http.server -d build/emu 8790
```
Abra `http://localhost:8790/` no Chrome ou Edge — você pode clicar nos pads/faders e **plugar o seu SMK-37 Pro via USB (WebMIDI)** para tocar o simulador ao vivo!

*(No Linux/macOS/WSL2 use `bash tools/build_sim.sh` com `emcc` ou `WASI_SDK`.)*

### 3. Importar os espectros reais do seu Sample Set Giubiasco (GrandOrgue)
```powershell
python tools\extract_giubiasco.py --sample-set "C:\Caminho\Para\Giubiasco" --report
powershell -ExecutionPolicy Bypass -File tools\build_sim.ps1
```

### 4. Rodar os testes automatizados (WASM + áudio estéreo + LCD)
```powershell
node tests\verify_smkorgan.mjs
```

### 5. Compilar o Firmware Real `.fwsc` (SMK-37 Pro)
Via WSL2 (Ubuntu) ou Linux x86_64 — o script baixa automaticamente o toolchain JieLi `pi32v2` e os 3 blobs Apache-2.0 do AC79 SDK V1.2.1 na primeira execução:
```powershell
wsl -d Ubuntu-24.04 -- bash /mnt/x/Rafael/Documents/SMKOrgan/tools/build_fw_wsl.sh
```
Saída: `build/smkorgan-smk37.fwsc` (identidade `SMK-37 Pro_800`).

---

## Mapa de Controles no SMK-37 Pro

| Controle | Função no SMKOrgan |
|---|---|
| **16 Pads RGB** (`KNOB BANK` troca banco) | **Banco 1 (`GO+ACC`):** 10 registros GO + 3 acoplamentos + Tremolo + Zimbelstern + TUTTI<br>**Banco 2 (`POS+PED`):** 8 registros Positivo + 4 registros Pedale + acoplamentos + TUTTI<br>**Banco 3 (`SETZER`):** 16 combinações instantâneas (01 Principale 8' .. 16 General Cancel) |
| **Faders 1–4** | `F1` Swell/Expressão · `F2` Reverb Mix · `F3` Reverb Size · `F4` Pipe Chiff |
| **`FADER BANK`** | Alterna Split das 37 teclas: `GO FULL` → `POS FULL` → `SPLIT I/II` → `SPLIT PED/II` |
| **`<` / `>`** e **`K2`** | Combinação Setzer anterior / próxima |
| **`PATCH` / `PARA` / `FX` / `GLOBE` / `SEQ REC`** | Telas `HOME` / `STOPS` / `ACOUSTICS` / `GLOBAL & MIDI` / `SAVE` |
| **`Mod Wheel`** | Caixa expressiva (Swell) contínua |
| **`Pedal`** | `SUSTAIN` ou pistão `NEXT SETZER` (configurável em `GLOBAL`) |
| **`KNOB BANK + FADER BANK`** | Tela de diagnóstico de hardware em tempo real |
| **USB MIDI Externo** | Ch 1 = Grande Organo · Ch 2 = Positivo · Ch 3 = Pedale · CC 7/11 Swell · CC 64 Sustain · CC 91 Reverb · CC 20–41 registros · PC 0–15 Setzers |

---

## Segurança antes de gravar no teclado físico

1. Valide sempre primeiro no simulador local (`http://localhost:8790/`) e com `node tests/verify_smkorgan.mjs`.
2. Teste o pacote `build/smkorgan-smk37.fwsc` no emulador de CPU/hardware [fm1-emu SMK-37](https://joakimeriksson.github.io/fm1-emu/smk37/).
3. Antes do primeiro flash físico, guarde backup da calibração de fábrica e tenha o pacote oficial `V016` da M-VAVE salvo para rollback seguro.
