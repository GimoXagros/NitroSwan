# NitroSwan V0.7.7-custom.r15

<img align="right" width="220" src="./logo.png" alt="The WonderSwan logo" />

This is a Bandai WonderSwan (Color/Crystal) & Benesse PocketChallenge V2
emulator for the Nintendo DS(i)/3DS. This custom release adds an optimized
Nintendo 3DS DSpico/DSi profile, English/Japanese/Korean menus, multilingual
filenames, per-game RAM cheats, and accuracy fixes based on the upstream 0.7.7
core.

## r15 정식판

3DS+DSpico에서 DSi 모드로 실행한다면 **DSi**, DS/DS Lite 또는 DS 모드라면
**DS** 파일을 선택하세요. 두 파일 모두 `-raster-sync.nds`로 끝납니다.
업데이트 전에는 설정과 세이브를 백업해 주세요.

- 게임을 바꿀 때 새 ROM을 읽기 전에 이전 게임의 화면 전송과 소리 출력을
  멈춥니다. 파일 선택을 취소하면 기존 게임을 계속할 수 있습니다. 읽다가 실패하면
  기존 게임을 재개하지 않으므로 목록에서 게임을 다시 선택해 주세요.
- 한글·일본어 메뉴와 파일명에 쓰는 글꼴을 VRAM에 16비트 단위로 전송합니다.
- 배경 지도와 스크롤, 스프라이트의 표시 시점을 맞춰 Final Lap Special의
  메뉴·출발 카운트·주행 화면에서 발생하던 깜박임과 화면 갈라짐을 줄였습니다.
- 화면을 다시 그릴 때 바뀌지 않은 부분을 재사용하고, PCM 버퍼에서 사용 가능한
  샘플 수에 맞춰 재생량을 조절합니다. 처리 속도가 부족하면 음높이나 지연이
  달라질 수 있습니다.

HUD46에서 그래픽·사운드·속도가 정상이라는 실기 보고를 받았습니다.
이후 추가한 게임 전환 수정은 실기 재확인이 필요합니다.
[검증 범위와 재현 순서](Docs/ReleaseValidation-r15.md)를 참고하세요.

## r14 공통 렌더러 개선

- **Final Lap 2000**의 출발선과 도로 가장자리, **Final Lap Special**의 출발 격자와
  적백색 연석, 잔디 무늬가 다시 보입니다. 게임별 예외 처리 없이 화면을 그리는
  도중 바뀌는 흑백·컬러 배경 팔레트를 해당 줄에 반영합니다.
- 같은 줄에서 같은 색을 여러 번 바꾸면 마지막 값만 기록합니다. 배경 타일은
  각 버퍼가 마지막으로 동기화된 뒤 바뀐 영역만 복사합니다. 스크롤과 창 표시용
  DMA 채널은 그대로 사용하며, 별도의 설정이나 세이브 변환은 필요 없습니다.

사용자가 실기에서 두 게임 모두 그래픽·속도·사운드에 이상이 없음을 확인했습니다.
실기 확인은 `BGSync-Test` 기준입니다. 버전 표시를 갱신한 최종 r14 DS 빌드는
melonDS에서 두 게임의 출발 및 주행 장면을 다시 확인했습니다.
[검증 결과와 남은 제한](Docs/FinalLapRaster.md)을 참고하세요.

## r13 배경 타일 및 치트 수정

- DS가 화면을 교체하기 전에 원더스완이 여러 프레임을 처리하더라도 표시 중인
  배경 타일을 덮어쓰지 않도록 수정했습니다. 충돌할 때만 별도 VRAM을 사용합니다.
- 치트 적용 시 ARM 레지스터를 복원하고 잘못된 메모리 접근으로 발생하던
  `Data abort`를 수정했습니다. ROM과 같은 폴더의 같은 이름을 가진 `.cht`를
  먼저 읽고, 없으면 `/nitroswan`과 `/data/nitroswan`에서 찾습니다.
  `File > Cheats`에서 A로 전환하면 불러온 파일에 저장됩니다. 원본은 백업하세요.
- ROM 교체 시 이전 카트리지 저장 데이터가 남지 않도록 하고, 짧은 저장 파일을
  읽지 못했을 때 자동 저장으로 덮어쓰지 않도록 했습니다.

사용자가 r13 실기 시험판에서 치트 적용과 게임 진행을 확인했습니다.
Final Lap 시리즈의 도로 그래픽 수정은 r14부터 적용됩니다.

> **r10 실기 확인:** 사용자가 One Piece/Digimon의 캐릭터 잔상·깨짐,
> 록맨&포르테 및 배경 팔레트 문제가 해결되었음을 확인했습니다.
> 이는 보고된 테스트 장면의 결과이며 모든 게임·모드의 완전한 정확성이나
> 성능 향상을 보증하지 않습니다. 검증 범위와 남은 제한은
> [r10 검증 기록](Docs/ReleaseValidation-r10.md)을 참고하십시오.

## r12 RTC

RTC 상태 레지스터에 쓸 때 읽기 전용 전원 손실 플래그를 보존하고 예약 비트를 마스킹합니다. DS·DSi 링크 ARM 회귀 검사는 두 가지 플래그 초기값에서 각각 256가지 입력을 검사합니다.

## r11 RTC

RTC 분 주기 출력 모드(상태 비트 `0x0A`)에서 카트리지 인터럽트 신호는 00~29초에 켜지고 30~59초에 꺼집니다. RTC 명령으로 모드를 선택하거나 해제할 때도 신호를 갱신합니다. [asie의 ws-rtc-test](https://codeberg.org/asie/ws-rtc-test)는 실제 카트리지에서 이 동작을 비교할 수 있는 테스트 ROM입니다.

## 0.7.7-custom.r10 렌더링 및 ROM 전환 수정

- 보이는 프레임의 sprite descriptor와 타일을 짝지어 OAM을 준비하도록 수정해
  다음 프레임의 sprite-table latch가 현재 캐릭터에 섞이지 않게 했습니다.
- ROM 교체·reset 시 이미 동작 중인 scroll/window HBlank DMA 0/3도 안전하게
  정지합니다. 사용자가 `디지몬 → 원피스 → 다이싱 나이트` 전환을 확인했습니다.
- Sphinx의 2bpp 변환에서 BG 뱅크 오프셋이 OBJ 목적지에 적용되던 주소 오류를
  수정했습니다. transparent BG와 opaque BG 목적지를 구분합니다.
- SwanCrystal/Color 기종에서도 실제 표시 모드가 흑백 또는 컬러 2bpp라면
  기존 팔레트 변환을 유지합니다. 컬러 4bpp raster의 완료 프레임별 재생은
  유지하며 이전 컬러 프레임의 이벤트가 새 흑백 화면에 남지 않게 했습니다.
- DS·DSi 각각 60개 linked-ARM 회귀 검사, 80개 Python 검사 및 host C 검사를
  통과했습니다. About·CI·배포 파일명을 r10으로 맞췄습니다.

r10은 [PR #11](https://github.com/GimoXagros/NitroSwan/pull/11)과
[PR #12](https://github.com/GimoXagros/NitroSwan/pull/12)를 반영한 `main`에서
배포했습니다. 기존 r8/r9 태그와 배포 파일은 비교·복구용으로 유지합니다.
CPU/native timing 모델, 게임별 whitelist, 저장 형식은 변경하지 않았습니다.

## 다운로드 및 프로젝트 안내

- **최신 정식 배포:** [v0.7.7-custom.r15](https://github.com/GimoXagros/NitroSwan/releases/tag/v0.7.7-custom.r15)
- **현재 작업 목록:** [TODO](NitroSwan_todo.txt)
- **개발·검증 절차:** [개발 가이드](Docs/DevelopmentGuide.md)
- **브랜치·태그·릴리즈 정책 및 복구 SHA:** [저장소 정리 기록](Docs/RepositoryMaintenance-r10.md)
- **원저자·포크 관리자·기여자:** [Contributors](CONTRIBUTORS.md)

r9는 r10으로 대체된 이전 프리릴리즈입니다. r7/r8/r9 당시의 미해결 항목이나
검증 대기 표시는 해당 버전을 기준으로 합니다. 과거 변경은 [History](History.txt),
당시 검증 근거는 [r7](Docs/ReleaseValidation-r7.md),
[r8](Docs/ReleaseValidation-r8.md), [r9](Docs/ReleaseValidation-r9.md)에 보존합니다.
r11에는 11월 RTC 프로토콜·BCD 시각 변환 수정이 포함됩니다. [RTC 검증 기록](Docs/RTC-Resolution-20261109.md)에서 레지스터별 동작과 검증 범위를 확인할 수 있습니다.

## 유지되는 주요 기능

- Nintendo 3DS의 DSpico/Pico Loader 환경에서 DSi 134 MHz CPU를 요청하고
  불안정한 75 Hz 화면 주사율 변경을 차단해 60 Hz 프레임 변환 경로를 사용합니다.
- 메뉴 언어는 `Options > Machine > Language`에서 영어/일본어/한국어로
  변경할 수 있으며 기존 설정 파일과 호환됩니다.
- UTF-8 및 기존 CP949 한글 파일명을 지원합니다. 한글/일본어 글꼴은 원본
  영문 메뉴와 같은 흰색-회색 계조 및 검은색 그림자 스타일로 표시됩니다.
- 게임별 `.cht` RAM 치트를 지원합니다. 자세한 형식은 아래 `Cheats` 절을
  참고하십시오.
- RTC 윤년·월말 및 레지스터 보정을 upstream 처리에 맞췄습니다. 잘못된 초 값은 다음 tick에 분 증가와 함께 보정합니다. [RTC 반영 범위와 검증](Docs/RTC-Resolution-20261109.md)을 참고하세요. 흑백 기종의 16KB RAM 범위 수정도 포함합니다.
- DSpico 디버거 RAM의 대용량 ROM은 그대로 보관하고 현재 표시되는 64KB
  ROM 뱅크만 DS 메인 RAM에 복사하는 프로젝트 전용 캐시를 사용합니다. 이
  방식은 NDS_Shared와 BlocksDS의 MPU 및 `memCached()`/`memUncached()` 구성을
  변경하지 않습니다.
- Pico Launcher가 전달하는 FAT 장치 경로를 유지하고 ROM을 제한된 크기의
  블록으로 읽어 최초 직접 실행 시 로딩 화면에서 멈추는 문제를 수정했습니다.
- 직접 실행한 ROM도 `/nitroswan`에 NVRAM을 저장합니다. 자동 저장은 기본으로
  켜져 있으며 기존 raw `.sav` 파일도 보조 입력 형식으로 불러올 수 있습니다.
- 화면이 나오지 않거나 사운드가 끊기는 회귀를 막기 위해 영상·사운드·CPU
  실시간 경로는 실기에서 검증된 `0.7.7-custom` 동작으로 복원했습니다.
- 알려진 게임 전용 CPU idle-loop 속도핵을 다시 활성화했습니다. 기본값은
  꺼짐이며 `Options > Machine > Cpu Speed Hacks`에서 켤 수 있습니다.
- `From TV Animation One Piece - Grand Battle Swan Colosseum`의 전투 하늘은
  background-color/palette RAM write-time event로 복원합니다. r7에서는 이를
  특정 게임 전용 경로가 아닌 공통 컬러 하드웨어 경로로 확장했습니다.
  r10에서는 보고된 캐릭터 모션 문제도 사용자의 실기 검사에서 해결되었습니다.
- `Mahjong Touryuumon`이 사용하는 `$A0` cartridge ROM opcode/immediate-fetch
  waitstate를 반영했습니다. 속도·사운드·입력은 DSpico 실기에서 정상 동작을
  확인했습니다.

### Which build should I use? / 빌드 선택

아래는 r15 정식 배포 파일입니다.

- `NitroSwan-DSi-0.7.7-custom.r15-raster-sync.nds`: DSi 모드의 3DS+DSpico/Pico Loader 및
  DSi용 권장 빌드입니다. 호환성을 위해 주사율 변경은 항상 꺼집니다.
- `NitroSwan-DS-0.7.7-custom.r15-raster-sync.nds`: DS/DS Lite 및 일반 DS-mode
  플래시카트용 빌드입니다.

## How to use

1. On first launch NitroSwan creates `/nitroswan` in the root of the SD card
 and writes a default `settings.cfg` there. Existing `nitroswan` folders in the
 current directory or under `/data` remain compatible. A FAT hidden attribute
 on the folder does not prevent settings, state, EEPROM, or SRAM access.
2. Now put game/bios files into a folder where you have (WonderSwan) roms, max
 768 files per folder. UTF-8 and legacy Korean CP949 filenames are supported
 (the filename buffer accepts up to 1023 bytes). You can use
 zip-files (as long as they use the deflate compression). CAUTION! Games that
 require SLOT-2 RAM can not be used with zip-files!
3. Depending on your flashcart you might have to DLDI patch the emulator.

The save files should be compatible with most other WonderSwan emulators.

When the emulator starts, you can either press L+R or tap on the screen to open
 up the menu. Now you can use the cross or touchscreen to navigate the menus, A
 or double tap to select an option, B or the top of the screen to go back a
 step.

To select between the tabs use R & L or the touchscreen.

Hold Start while starting a game to enter the boot rom settings, the internal
 EEPROM is saved when saving settings.

Since the DS/DS Lite only has 4MB of RAM you will need a SLOT-2/GBA cart with
 RAM to play games larger than 2MB.

## Menu

### File

* Load Game: Select a game to load.
* Load State: Load a previously saved state of the currently running game.
* Save State: Save a state of the currently running game.
* Load NVRAM: Load non volatile ram (EEPROM/SRAM) for the currently running game.
* Save NVRAM: Save non volatile ram (EEPROM/SRAM) for the currently running game.
  NitroSwan writes native `.ram` or `.eeprom` files in `/nitroswan`; raw `.sav`
  files of the expected cartridge size are also accepted when loading.
* Load Patch: Apply an IPS patch to the currently loaded ROM.
* Cheats: Enable or disable cheats loaded from the current game's `.cht` file.
* Save Settings: Save the current settings (and internal EEPROM).
* Reset Game: Reset the currently running game.

### Options

* Controller:
  * Autofire: Select if you want autofire.
  * Swap A/B: Swap which NDS button is mapped to which WS button.
  * Alternate layout: See Controls.
* Display:
  * Gamma: Lets you change the gamma ("brightness").
  * Contrast: Lets you change the contrast.
  * B&W Palette: Here you can select the palette for B & W games.
  * Border: Choose what to show outside the WS screen.
* Machine:
  * Machine: Select the emulated machine. Auto is recommended for normal use; fixed models are for compatibility testing.
  * Select WS Bios: Load a real WS Bios.
  * Select WS Color Bios: Load a real WS Color Bios.
  * Select WS Crystal Bios: Load a real WS Crystal Bios.
  * Import Internal EEPROM: Load a special internal EEPROM.
  * Clear Internal EEPROM: Reset internal EEPROM.
  * Headphones: Select whether headphones are connected or not.
  * Cpu speed hacks: Allow speed hacks.
  * Language: Select English, Japanese, or Korean menus.
* Settings:
  * Speed: Switch between speed modes.
    * Normal: Game runs at its normal speed.
    * 200%: Game can run up to double speed.
    * Max: Games can run up to 4 times normal speed.
    * 50%: Game runs at half speed.
  * Allow Refresh Change: Allow the Wonderswan to change NDS refresh rate.
  * Autoload State: Toggle Savestate autoloading. Automagically load the savestate associated with the selected game.
  * Autoload NVRAM: Toggle EEPROM/SRAM autoloading. Automagically load the EEPROM/SRAM associated with the selected game.
  * Autosave NVRAM: Save EEPROM/SRAM when opening the menu or quitting. Enabled by default.
  * Autosave Settings: This will save settings when leaving menu if any changes are made.
  * Autopause Game: Toggle if the game should pause when opening the menu.
  * Powersave 2nd Screen: Turns off the menu screen and its backlight during gameplay when enabled. Opening the menu turns it back on. To keep it lit, set this to Off and use File > Save Settings. This is intentional power saving, not a rendering error.
  * Emulator on Bottom: Select if top or bottom screen should be used for emulator, when menu is active emulator screen is always on top.
  * Autosleep: Doesn't work.
* WonderWitch: Tools for interacting with a WonderWitch.
  * See WonderWitch.md for more information.
* BootFriend: For uploading/downloading files with BootFriend.
* Debug:
  * Debug Output: Show FPS and logged text.
  * Disable Foreground: Turn on/off foreground rendering.
  * Disable Background: Turn on/off background rendering.
  * Disable Sprites: Turn on/off sprite rendering.
  * Disable Windows: Turn on/off window effects.
  * Step Frame: Emulate one frame.

### About

Some info about the emulator and game...

## Cheats

Put a text file beside the game with the same basename and a `.cht` extension.
For example, `MyGame.wsc` uses `MyGame.cht`. For ZIP files, use the archive
basename. If this file cannot be opened, NitroSwan checks `/nitroswan` and then
`/data/nitroswan` for the saved game basename. Only one file is loaded.
Press A in `File > Cheats` to toggle an entry. NitroSwan saves the enabled
state back to the file it loaded, even after the working directory changes.
Keep a backup: toggling rewrites the parsed entries, not comments or formatting.

```text
# Address:value enabled description
01234:7F 1 Infinite energy
01235FF 0 Disabled example

# Conditional: write value only when the current byte equals compare
01236?10:20 1 Conditional example
```

Addresses and values are hexadecimal. For stability, this release accepts only
the WonderSwan internal RAM/current SRAM range `00000`-`1FFFF`, up to 64 entries,
and one-byte writes. Blank lines and lines beginning with `#` or `;` are ignored.
Codes without an enabled flag are loaded disabled.

## Build

BlocksDS and the pinned recursive submodules are required. Follow the
[development guide](Docs/DevelopmentGuide.md) to clone this fork and initialize
its dependencies. Check out tag `v0.7.7-custom.r15` with its pinned submodules for this release.
The download uses both timing flags below; omit both for a baseline comparison.
For the tested BlocksDS image, see the [CI configuration](.github/workflows/build.yaml) at this revision.
Run the regression suite first, then build:

```sh
python3 tools/run_core_regressions.py
make NAME=NitroSwan-DS-0.7.7-custom.r15 RASTER_COMPAT=1 RASTER_STREAM_SYNC=1
```

The DSi/DSpico build is:

```sh
make NAME=NitroSwan-DSi-0.7.7-custom.r15 RASTER_COMPAT=1 RASTER_STREAM_SYNC=1 DSPICO_3DS_BUILD=1 \
  SPECS="$BLOCKSDS/sys/crts/dsi_arm9.specs"
```

Historical r2-r6 validation covers the following test cases.
The r2 DSi base was verified with Pico Launcher/DSpico on Nintendo 3DS for
direct ROM launch, gameplay, menu operation, automatic folder/config creation,
NVRAM save creation, exit-time saving and save reload. The r3 bank cache is
covered by host regressions and complete DS/DSi builds. The One Piece combat
character and battle-sky fixes in the r6 title-specific path were verified for both the Japanese original and
Korean-patched ROM on DSpico hardware; graphics, speed, sound and input remained
normal. Mahjong Touryuumon's speed, sound and input were also verified on DSpico
hardware.

The r10 release includes the user-verified character-motion and Rockman palette
corrections; untested scenes/modes remain outside that result. Keep commercial ROMs, external BIOS
dumps and saves local-only in `.local-test-assets/`; never attach them to PRs,
Actions artifacts or releases. Existing fonts and replacement IPL assets are
legitimate tracked build inputs, not private test dumps.

Run `python3 tools/validate_localization.py` before building. It verifies the
translation table, binary font structure, duplicate keys, and complete
Japanese/Korean glyph coverage.

## Controls

### WonderSwan

```text
Start is mapped to WS Start.
Select is mapped to WS Sound.
In horizontal games the d-pad is mapped to WS X1-X4. A & B buttons are mapped to WS A & B.
Holding L or R maps the dpad to WS Y1-Y4.

In vertical games the d-pad is mapped to WS Y1-Y4. A, B, X & Y are mapped to WS X1-X4.

In alternate layout it is the same as normal horizontal, except L, R, X & Y are
mapped to WS Y1-Y4. To open the menu use L+Select.
```

### Pocket Challenge V2

```text
Dpad is mapped to up, down, left & right.
L is mapped to Escape.
R & X is mapped to Voice/View.
A is mapped to Clear.
B is mapped to Circle.
Y is mapped to Pass.
```

## Games

Known limitations in this custom release:

* Beatmania: Game is too large even for the DSi. Can be used with a 16MB SLOT-2 card or on 3DS.
* Chou Denki Card Game: You need to initialize NVRAM, the last item on the first page (初期化).
* The standalone opcode-fetch timing ROM still needs WonderSwan hardware vectors;
  Mahjong Touryuumon itself is verified on DSpico.
* Dicing Knight: sprite priority can place shadows in front of the player.

## Accuracy

I've made a few test programs for the WonderSwan to be able to really make sure
 it is as accurate as possible.

* [WSCPUTest](https://github.com/FluBBaOfWard/WSCpuTest) - Tests functions of the NEC V30MZ CPU instructions.
* [WSTimingTest](https://github.com/FluBBaOfWard/WSTimingTest) - Tests timing of the NEC V30MZ CPU instruction.
* [WSHWTest](https://github.com/FluBBaOfWard/WSHWTest) - Tests other HW of the WS SOC.
* [KarnakTest](https://github.com/FluBBaOfWard/KarnakTest) - Tests the Karnak mapper in certain cartridges.

Other test programs I have used to get better accuracy.

* [WS-Test-Suite](https://github.com/asiekierka/ws-test-suite) - Lots of small tests.
* [RTC Test](https://forums.nesdev.org/viewtopic.php?t=21513) Tests the RTC in certain cartridges.

## Credits

Original emulator: **Fredrik Ahlström (FluBBaOfWard)**. Custom fork maintenance,
release integration and user hardware testing: **GimoXagros (Xagros)**.
See [CONTRIBUTORS.md](CONTRIBUTORS.md) for attribution and contributor identity notes.


```text
Huge thanks to Loopy for the incredible PocketNES, without it this emu would probably never have been made.
Thanks to:
asie for info and inspiration. https://ws.nesdev.org/wiki/WSdev_Wiki
Ed Mandy (Flavor) for WonderSwan info & flashcart. https://www.flashmasta.com
Koyote for WonderSwan info.
Alex Marshall (trap15) for WonderSwan info. http://daifukkat.su/docs/wsman/
Guy Perfect for WonderSwan info http://perfectkiosk.net/stsws.html
Godzil for the boot rom stubs. https://github.com/Godzil/NewOswan
lidnariq for RTC info.
plasturion for some BnW palettes.
Dwedit for help and inspiration with a lot of things. https://www.dwedit.org
```

Fredrik Ahlström

<https://bsky.app/profile/therealflubba.bsky.social>

<https://www.github.com/FluBBaOfWard>

X/Twitter @TheRealFluBBa
