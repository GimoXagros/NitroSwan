#include <nds.h>
#include <stdio.h>
#include <string.h>

#include "FileHandling.h"
#include "Shared/EmuMenu.h"
#include "Shared/EmuSettings.h"
#include "Shared/FileHelper.h"
#include "Shared/IPSPatch.h"
#include "Shared/AsmExtra.h"
#include "Shared/CartridgeRAM.h"
#include "Main.h"
#include "Gui.h"
#include "Cart.h"
#include "cpu.h"
#include "Gfx.h"
#include "io.h"
#include "Memory.h"
#include "InternalEEPROM.h"
#include "WonderWitch.h"
#include "WSCart/WSCart.h"
#include "Localization.h"
#include "Cheats.h"
#include "DspicoRomCache.h"
#include "PaletteRaster.h"
#ifdef WSC_VIDEO_TRACE
#include "RendererTrace.h"
#endif

extern u8 flashMemChanged;		// From FlashMemory.s

static const char *const folderName = "nitroswan";
static const char *const settingName = "settings.cfg";
static const char *const configMagic = "cf2";
static const char *const wsEepromName = "wsinternal.eeprom";
static const char *const wscEepromName = "wscinternal.eeprom";
static const char *const scEepromName = "scinternal.eeprom";
static const char *const nitroSwanName = "@ NitroSwan @";
static bool nvramReadFailed;

char translateDSChar(u16 char16);

ConfigData cfg;

//---------------------------------------------------------------------------------
void applyConfigData(void) {
	emuSettings   = cfg.emuSettings & ~EMUSPEED_MASK; // Clear speed setting.
#ifdef DSPICO_3DS_BUILD
	// The 75 Hz VCOUNT refresh trick is unreliable in 3DS DS(i) mode.
	// Use the existing 60 Hz pacing/frame-conversion path instead.
	emuSettings  &= ~ALLOW_REFRESH_CHG;
#endif
	gBorderEnable = (cfg.config & 1) ^ 1;
	setUiLanguage((cfg.config >> 1) & 3);
	gPaletteBank  = cfg.palette;
	gGammaValue   = cfg.gammaValue & 0xF;
	gContrastValue = (cfg.gammaValue >> 4) & 0xF;
	sleepTime     = cfg.sleepTime;
	joyCfg        = (joyCfg & ~0x400) | ((cfg.controller & 1) << 10);
	joyMapping    = (joyMapping & ~1) | ((cfg.controller & 2) >> 1);
	gMachineSet   = (cfg.machine >> 1) & 0x7;
	strlcpy(currentDir, cfg.currentPath, sizeof(currentDir));
	if (strlen(cfg.wonderWitchPath) == 0) {
		strlcpy(cfg.wonderWitchPath, cfg.currentPath, sizeof(cfg.wonderWitchPath));
	}
	strlcpy(wwDir, cfg.wonderWitchPath, sizeof(currentDir));
	if (gMachineSet != HW_AUTO) {
		gMachine = gMachineSet;
	}
	pauseEmulation = emuSettings & AUTOPAUSE_EMULATION;
}

void updateConfigData(void) {
	strcpy(cfg.magic, configMagic);
	cfg.emuSettings = emuSettings & ~EMUSPEED_MASK; // Clear speed setting.
	cfg.config      = ((gBorderEnable & 1) ^ 1) | (getUiLanguage() << 1);
	cfg.palette     = gPaletteBank;
	cfg.gammaValue  = (gGammaValue & 0xF) | (gContrastValue << 4);
	cfg.sleepTime   = sleepTime;
	cfg.controller  = ((joyCfg >> 10) & 1) | (joyMapping & 1) << 1;
	cfg.machine     = (gMachineSet & 7) << 1;
	strlcpy(cfg.currentPath, currentDir, sizeof(cfg.currentPath));
	strlcpy(cfg.wonderWitchPath, wwDir, sizeof(cfg.currentPath));
}

void initSettings() {
	memset(&cfg, 0, sizeof(ConfigData));
	cfg.emuSettings = AUTOPAUSE_EMULATION | AUTOLOAD_NVRAM | AUTOSAVE_NVRAM
			| AUTOSLEEP_OFF | ENABLE_HEADPHONES | ALLOW_REFRESH_CHG;
#ifdef DSPICO_3DS_BUILD
	cfg.emuSettings &= ~ALLOW_REFRESH_CHG;
#endif
	cfg.gammaValue = 0x30;
	cfg.config = ((PersonalData->language == 0)
			? UI_LANGUAGE_JAPANESE : UI_LANGUAGE_ENGLISH) << 1;
	cfg.sleepTime = 60*60*5;
	cfg.birthYear[0] = 0x19;
	cfg.birthYear[1] = 0x99;
	cfg.birthMonth = bin2BCD(PersonalData->birthMonth);
	cfg.birthDay = bin2BCD(PersonalData->birthDay);
	cfg.machine = ((PersonalData->language == 0) ? 0 : 1) | (HW_AUTO<<1);

	int i;
	for (i = 0; i < 13; i++) {
		s16 char16 = nitroSwanName[i];
		cfg.name[i] = translateDSChar(char16);
	}
//	for (i = 0; i < PersonalData->nameLen; i++) {
//		s16 char16 = PersonalData->name[i];
//		debugIO(char16, 0, "C");
//		cfg.name[i] = translateDSChar(char16);
//	}
	cfg.name[i] = 0;
	applyConfigData();
}

char translateDSChar(u16 char16) {
	// Translate numbers.
	if (char16 > 0x2F && char16 < 0x3A) {
		return char16 - 0x2F;
	}
	// Translate normal chars.
	if ((char16 > 0x40 && char16 < 0x5B) || (char16 > 0x60 && char16 < 0x7B)) {
		return (char16 & 0x1F) + 10;
	}
	// Check for heart (♥︎).
	if (char16 == 0xE017 || char16 == 0x0040) {
		return 0x25;
	}
	// Check for note (♪).
	if (char16 == 0x266A) {
		return 0x26;
	}
	// Check for plus (+).
	if (char16 == 0x002B) {
		return 0x27;
	}
	// Check for minus/dash (-).
	if (char16 == 0x002D || char16 == 0x30FC) {
		return 0x28;
	}
	// Check for different question marks (?).
	if (char16 == 0x003F || char16 == 0xFF1F || char16 == 0xE011) {
		return 0x29;
	}
	// Check for different dots/full stop (.).
	if (char16 == 0x002E || char16 == 0x3002) {
		return 0x2A;
	}
	return 0; // Space
}

bool updateSettingsFromWS() {
	bool changed = false;
	IntEEPROM *intProm = (IntEEPROM *)intEeprom.memory;

	WSUserData *userData = &intProm->userData;
	if (cfg.birthYear[0] != userData->birthYear[0]
		|| cfg.birthYear[1] != userData->birthYear[1]) {
		cfg.birthYear[0] = userData->birthYear[0];
		cfg.birthYear[1] = userData->birthYear[1];
		changed = true;
	}
	if (cfg.birthMonth != userData->birthMonth) {
		cfg.birthMonth = userData->birthMonth;
		changed = true;
	}
	if (cfg.birthDay != userData->birthDay) {
		cfg.birthDay = userData->birthDay;
		changed = true;
	}
	if (cfg.sex != userData->sex) {
		cfg.sex = userData->sex;
		changed = true;
	}
	if (cfg.bloodType != userData->bloodType) {
		cfg.bloodType = userData->bloodType;
		changed = true;
	}
	if (memcmp(cfg.name, userData->name, 16) != 0) {
		memcpy(cfg.name, userData->name, 16);
		changed = true;
	}
	settingsChanged |= changed;
	return changed;
}

int loadSettings() {
	FILE *file = NULL;
	if (ensureFolder(folderName)) {
		return 1;
	}
#ifdef WSC_VIDEO_TRACE
	rendererTraceSetDataDirectory();
#endif
	if ((file = fopen(settingName, "rb"))) {
		int len = fread(&cfg, 1, sizeof(ConfigData), file);
		fclose(file);
		const bool legacyConfig = memcmp(cfg.magic, "cfg", sizeof(cfg.magic)) == 0;
		const bool currentConfig = memcmp(cfg.magic, "cf2", sizeof(cfg.magic)) == 0;
		if ((legacyConfig || currentConfig) && len == sizeof(ConfigData)) {
			// Older builds had an autosave flag but did not expose or enable it.
			// Migrate once; after cf2 is written the user's menu choice is kept.
			if (legacyConfig) {
				cfg.emuSettings |= AUTOSAVE_NVRAM;
			}
			applyConfigData();
			if (legacyConfig) {
				updateConfigData();
				FILE *upgradeFile = fopen(settingName, "wb");
				if (upgradeFile) {
					fwrite(&cfg, 1, sizeof(ConfigData), upgradeFile);
					fclose(upgradeFile);
				}
			}
			settingsChanged = false;
			infoOutput("Settings loaded.");
			return 0;
		}
		updateConfigData();
		infoOutput("Error in settings file.");
		return 1;
	}

	// First launch: persist the defaults prepared by initSettings().
	updateConfigData();
	if ((file = fopen(settingName, "wb"))) {
		int len = fwrite(&cfg, 1, sizeof(ConfigData), file);
		fclose(file);
		if (len == sizeof(ConfigData)) {
			settingsChanged = false;
			infoOutput("Settings saved.");
			return 0;
		}
	}
	if (file) {
		infoOutput("Couldn't save settings.");
	}
	else {
		infoOutput("Couldn't open file:");
		infoOutput(settingName);
	}
	return 1;
}

int saveSettings() {
	updateConfigData();

	FILE *file;
	int result = 1;
	if (!findFolder(folderName)
		&& (file = fopen(settingName, "wb"))) {
		int len = fwrite(&cfg, 1, sizeof(ConfigData), file);
		fclose(file);
		if (len == sizeof(ConfigData)) {
			settingsChanged = false;
			infoOutput("Settings saved.");
			result = 0;
		}
		else {
			infoOutput("Couldn't save settings.");
		}
	}
	else {
		infoOutput("Couldn't open file:");
		infoOutput(settingName);
	}
	saveIntEeproms();
	return result;
}

static void loadFlashMem() {
	FILE *flashFile;
	char flashName[FILENAME_MAX_LENGTH];
	int saveSize = gRomSize;
	void *nvMem = (void *)romSpacePtr;

	setFileExtension(flashName, currentFilename, ".flash", sizeof(flashName));

	if (findFolder(folderName)) {
		return;
	}
	if ((flashFile = fopen(flashName, "rb"))) {
		if (fread(nvMem, 1, saveSize, flashFile) != saveSize) {
			infoOutput("Bad Flash file:");
			infoOutput(flashName);
		}
		fclose(flashFile);
		infoOutput("Loaded Flash.");
	}
	else {
		infoOutput("Couldn't open Flash file:");
		infoOutput(flashName);
	}
}

// Recheck the mapper sizes at the I/O boundary: IPS and reset can also
// rebuild the mapper without going through the ROM browser.
static bool cartStorageFits(void) {
	return (unsigned)sramSize <= sizeof(cartSRAM)
		&& (unsigned)eepromSize <= sizeof(cartEepromMem);
}

void loadNVRAM() {
	if (!gameInserted || !cartStorageFits()) {
		return;
	}
	loadFlashMem();
	FILE *wssFile;
	char nvRamName[FILENAME_MAX_LENGTH];
	int saveSize = 0;
	void *nvMem = NULL;

	if (sramSize > 0) {
		saveSize = sramSize;
		nvMem = cartSRAM;
		setFileExtension(nvRamName, currentFilename, ".ram", sizeof(nvRamName));
	}
	else if (eepromSize > 0) {
		saveSize = eepromSize;
		nvMem = cartEepromMem;
		setFileExtension(nvRamName, currentFilename, ".eeprom", sizeof(nvRamName));
	}
	else {
		return;
	}
	if (findFolder(folderName)) {
		return;
	}
	wssFile = fopen(nvRamName, "rb");
	if (!wssFile) {
		// Accept raw .sav dumps from other emulators while retaining NitroSwan's
		// native .ram/.eeprom names for output and backward compatibility.
		setFileExtension(nvRamName, currentFilename, ".sav", sizeof(nvRamName));
		wssFile = fopen(nvRamName, "rb");
	}
	if (wssFile) {
		// Do not partially import a truncated file or let the next automatic
		// save overwrite the only copy after a failed read.
		nvramReadFailed = fseek(wssFile, 0, SEEK_END) != 0
			|| ftell(wssFile) < saveSize || fseek(wssFile, 0, SEEK_SET) != 0
			|| fread(nvMem, 1, saveSize, wssFile) != saveSize;
		if (nvramReadFailed) {
			infoOutput("Bad NVRAM file:");
			infoOutput(nvRamName);
		}
		else {
			infoOutput("Loaded NVRAM.");
		}
		fclose(wssFile);
	}
	else {
		infoOutput("Couldn't open NVRAM file:");
		infoOutput(nvRamName);
	}
}

static void saveFlashMem() {
	if (!flashMemChanged) {
		return;
	}
	FILE *flashFile;
	char flashName[FILENAME_MAX_LENGTH];
	int saveSize = gRomSize;
	void *nvMem = (void *)romSpacePtr;

	setFileExtension(flashName, currentFilename, ".flash", sizeof(flashName));

	if (findFolder(folderName)) {
		return;
	}
	if ((flashFile = fopen(flashName, "wb"))) {
		if (fwrite(nvMem, 1, saveSize, flashFile) != saveSize) {
			infoOutput("Couldn't write Flash file:");
			infoOutput(flashName);
		}
		else {
			flashMemChanged = 0;
			infoOutput("Saved Flash.");
		}
		fclose(flashFile);
	}
	else {
		infoOutput("Couldn't open Flash file:");
		infoOutput(flashName);
	}
}

void saveNVRAM() {
	if (!gameInserted || !cartStorageFits()) {
		return;
	}
	saveFlashMem();
	if (nvramReadFailed) {
		infoOutput("NVRAM read failed. Not saved.");
		return;
	}
	FILE *wssFile;
	char nvRamName[FILENAME_MAX_LENGTH];
	int saveSize = 0;
	void *nvMem = NULL;

	if (sramSize > 0) {
		saveSize = sramSize;
		nvMem = cartSRAM;
		setFileExtension(nvRamName, currentFilename, ".ram", sizeof(nvRamName));
	}
	else if (eepromSize > 0) {
		saveSize = eepromSize;
		nvMem = cartEepromMem;
		setFileExtension(nvRamName, currentFilename, ".eeprom", sizeof(nvRamName));
	}
	else {
		return;
	}
	if (findFolder(folderName)) {
		return;
	}
	if ((wssFile = fopen(nvRamName, "wb"))) {
		if (fwrite(nvMem, 1, saveSize, wssFile) != saveSize) {
			infoOutput("Couldn't write correct number of bytes.");
		}
		else {
			infoOutput("Saved NVRAM.");
		}
		fclose(wssFile);
	}
	else {
		infoOutput("Couldn't open NVRAM file:");
		infoOutput(nvRamName);
	}
}

void loadState() {
	if (gameInserted) {
		loadDeviceState(folderName);
	}
}

void saveState() {
	if (gameInserted) {
		saveDeviceState(folderName);
	}
}

//---------------------------------------------------------------------------------
int loadIntEeprom(const char *name, u8 *dest, int size) {
	FILE *file;
	if ((file = fopen(name, "r"))) {
		fread(dest, 1, size, file);
		fclose(file);
		infoOutput("Internal EEPROM loaded.");
		return 0;
	}

	infoOutput("Couldn't open file:");
	infoOutput(name);
	return 1;
}

int saveIntEeprom(const char *name, const u8 *source, int size) {
	FILE *file;
	if ((file = fopen(name, "w"))) {
		fwrite(source, 1, size, file);
		fclose(file);
		infoOutput("Internal EEPROM saved.");
		return 0;
	}

	infoOutput("Couldn't open file:");
	infoOutput(name);
	return 1;
}

static void initIntEepromWS(IntEEPROM *intProm) {
	WSUserData *userData = &intProm->userData;
	memcpy(userData->name, cfg.name, 16);
	userData->birthYear[0] = cfg.birthYear[0];
	userData->birthYear[1] = cfg.birthYear[1];
	userData->birthMonth = cfg.birthMonth;
	userData->birthDay = cfg.birthDay;
	userData->sex = cfg.sex;
	userData->bloodType = cfg.bloodType;
}
static void initIntEepromWSC(IntEEPROM *intProm) {
	initIntEepromWS(intProm);
	intProm->splashData.consoleFlags = 3;
}
static void initIntEepromSC(IntEEPROM *intProm) {
	initIntEepromWSC(intProm);
	WSBootSplash *splashData = &intProm->splashData;
	splashData->crystalLCD70 = 0xd0;
	splashData->crystalLCD71 = 0x77;
	splashData->crystalLCD72 = 0xf7;
	splashData->crystalLCD73 = 0x06;
	splashData->crystalLCD74 = 0xe2;
	splashData->crystalLCD75 = 0x0a;
	splashData->crystalLCD76 = 0xea;
	splashData->crystalLCD77 = 0xee;
}

static void clearIntEepromWS() {
	memset(wsEepromMem, 0, sizeof(wsEepromMem));
	initIntEepromWS((IntEEPROM *)wsEepromMem);
}
static void clearIntEepromWSC() {
	memset(wscEepromMem, 0, sizeof(wscEepromMem));
	initIntEepromWSC((IntEEPROM *)wscEepromMem);
}
static void clearIntEepromSC() {
	memset(scEepromMem, 0, sizeof(scEepromMem));
	initIntEepromSC((IntEEPROM *)scEepromMem);
}

int loadIntEeproms() {
	int status = 0;
	clearIntEepromWS();
	clearIntEepromWSC();
	clearIntEepromSC();
	if (!findFolder(folderName)) {
		status = loadIntEeprom(wsEepromName, wsEepromMem, sizeof(wsEepromMem));
		status |= loadIntEeprom(wscEepromName, wscEepromMem, sizeof(wscEepromMem));
		status |= loadIntEeprom(scEepromName, scEepromMem, sizeof(scEepromMem));
	}
	return status;
}

int saveIntEeproms() {
	int status = 1;
	if (!findFolder(folderName)) {
		switch (gSOC) {
			case SOC_ASWAN:
				status = saveIntEeprom(wsEepromName, wsEepromMem, sizeof(wsEepromMem));
				break;
			case SOC_SPHINX:
				status = saveIntEeprom(wscEepromName, wscEepromMem, sizeof(wscEepromMem));
				break;
			case SOC_SPHINX2:
				status = saveIntEeprom(scEepromName, scEepromMem, sizeof(scEepromMem));
				break;
		}
	}
	return status;
}

void selectEEPROM() {
	pauseEmulation = true;
	ui10();
	const char *eepromName = browseForFileType(".eeprom");
	if (eepromName) {
		switch (gSOC) {
			case SOC_SPHINX:
				loadIntEeprom(eepromName, wscEepromMem, sizeof(wscEepromMem));
				break;
			case SOC_SPHINX2:
				loadIntEeprom(eepromName, scEepromMem, sizeof(scEepromMem));
				break;
		}
	}
	backOutOfMenu();
}

void clearIntEeproms() {
	switch (gSOC) {
		case SOC_ASWAN:
			clearIntEepromWS();
			break;
		case SOC_SPHINX:
			clearIntEepromWSC();
			break;
		case SOC_SPHINX2:
			clearIntEepromSC();
			break;
	}
}

//---------------------------------------------------------------------------------
bool loadGame(const char *gameName) {
	if (gameName) {
		dspicoRomCacheDisable();
		cls(0);
		drawText(tr("     Please wait, loading."), 11, 0);
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
		char diagnosticLine[64];
		snprintf(diagnosticLine, sizeof(diagnosticLine), "D0 main=%lu dsi=%d",
				(unsigned long)allocatedRomMemSize, isDSiMode());
		drawText(diagnosticLine, 12, 0);
#endif
		u32 maxSize = allocatedRomMemSize;
		u8 *romPtr = allocatedRomMem;
		RAM_TYPE expansionType = DETECT_RAM;
		gRomSize = loadROM(romPtr, gameName, maxSize);
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
		snprintf(diagnosticLine, sizeof(diagnosticLine), "D1 rom=%lu",
				(unsigned long)gRomSize);
		drawText(diagnosticLine, 13, 0);
#endif
		if (!gRomSize) {
			// Enable Expansion RAM in GBA port
			drawText(tr("        Trying Exp-RAM."), 10, 0);
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D2 probe expansion", 14, 0);
#endif
			expansionType = cartRamInit(DETECT_RAM);
			if (expansionType != DETECT_RAM) {
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
				drawText("D3 expansion found", 15, 0);
#endif
				drawText(tr("         Using Exp-RAM."), 10, 0);
				infoOutput("Using Exp-RAM.");
				romPtr = (u8 *)cartRamUnlock();
				maxSize = cartRamSize();
				gRomSize = loadROM(romPtr, gameName, maxSize);
				if (gRomSize && expansionType != N3DS_RAM) {
					enableSlot2Cache();
				}
			}
		}
		else {
			cartRamLock();
		}

		if (gRomSize) {
			// The loader has already overwritten the previous cartridge. Never
			// run it or autosave its data under a rejected image's filename.
			gameInserted = false;
			powerIsOn = false;
			if (gRomSize < sizeof(WsHeader) || gRomSize > maxSize) {
				infoOutput("Invalid ROM size.");
				gRomSize = 0;
				return true;
			}
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D4 cartridge setup", 14, 0);
#endif
			maxRomSize = maxSize;
			romSpacePtr = romPtr;
#ifdef DSPICO_3DS_BUILD
			if (expansionType == N3DS_RAM) {
				dspicoRomCacheInit(romPtr, gRomSize, allocatedRomMem, allocatedRomMemSize);
			}
#endif

#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D4a cache ready", 14, 0);
#endif
			setEmuSpeed(0);
			checkMachine();
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D4b machine ready", 14, 0);
#endif
			paletteRasterPrepareStateRestore();
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D4c renderer stopped", 14, 0);
#endif
			loadCart();
			if (!cartStorageFits()) {
				infoOutput("Unsupported save size.");
				return true;
			}
			// A new cartridge starts like a cold boot, even without a save file.
			// Soft reset calls loadCart directly and keeps unsaved changes.
			memset(cartSRAM, 0, sizeof(cartSRAM));
			memset(cartEepromMem, 0, sizeof(cartEepromMem));
			flashMemChanged = 0;
			nvramReadFailed = false;
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D4d cart reset", 14, 0);
#endif
			paletteRasterConfigure(gGameHeader);
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D5 cartridge ready", 15, 0);
#endif
			setupEmuBackground();
			gameInserted = true;
			if (emuSettings & AUTOLOAD_NVRAM) {
				loadNVRAM();
			}
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D6 nvram ready", 16, 0);
#endif
			if (emuSettings & AUTOLOAD_STATE) {
				loadState();
			}
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D6a state ready", 16, 0);
#endif
			cheatsLoad(gameName);
#ifdef DSPICO_LAUNCH_DIAGNOSTIC
			drawText("D6b cheats ready", 16, 0);
			drawText("D7 launch", 17, 0);
			swiWaitForVBlank();
			swiWaitForVBlank();
#endif
			powerIsOn = true;
			closeMenu();
			return false;
		}
	}
	return true;
}

void selectGame() {
	pauseEmulation = true;
	ui10();
	const char *gameName = browseForFileType(FILEEXTENSIONS".zip");
	loadGame(gameName);
	backOutOfMenu();
}

void checkMachine() {
	if (gRomSize < sizeof(WsHeader)) {
		return;
	}
	char fileExt[8];
	getFileExtension(fileExt, currentFilename);
	if (romSpacePtr[gRomSize - 9] != 0 || strstr(fileExt, ".wsc")) {
		gFileType = HW_WONDERSWANCOLOR;
	}
	else if (strstr(fileExt, ".pc2") || strstr(fileExt, ".pcv2")) {
		gFileType = HW_POCKETCHALLENGEV2;
	}
	else {
		gFileType = HW_WONDERSWAN;
	}
	if (gMachineSet == HW_AUTO) {
		gMachine = gFileType;
	}
	else {
		gMachine = gMachineSet;
	}
}

//---------------------------------------------------------------------------------
void ejectCart() {
	paletteRasterConfigure(NULL);
	cheatsReset();
	dspicoRomCacheDisable();
	gRomSize = 0x200000;
	memset((void *)romSpacePtr, -1, gRomSize);
	gameInserted = false;
}

//---------------------------------------------------------------------------------
static int loadBIOS(void *dest, const char *fPath, const int maxSize) {
	char tempString[FILEPATH_MAX_LENGTH];
	char *sPtr;

	cls(0);
	strlcpy(tempString, fPath, sizeof(tempString));
	if ((sPtr = strrchr(tempString, '/'))) {
		sPtr[0] = 0;
		sPtr += 1;
		chdir("/");
		chdir(tempString);
		// Shared loadROM records every successful load as the save basename.
		char gameFilename[sizeof(currentFilename)];
		strlcpy(gameFilename, currentFilename, sizeof(gameFilename));
		int size = loadROM(dest, sPtr, maxSize);
		strlcpy(currentFilename, gameFilename, sizeof(currentFilename));
		return size;
	}
	return 0;
}

int loadBnWBIOS(void) {
	if (loadBIOS(biosSpace, cfg.monoBiosPath, sizeof(biosSpace))) {
		g_BIOSBASE_BNW = biosSpace;
		return 1;
	}
	g_BIOSBASE_BNW = NULL;
	return 0;
}

int loadColorBIOS(void) {
	if (loadBIOS(biosSpaceColor, cfg.colorBiosPath, sizeof(biosSpaceColor))) {
		g_BIOSBASE_COLOR = biosSpaceColor;
		return 1;
	}
	g_BIOSBASE_COLOR = NULL;
	return 0;
}

int loadCrystalBIOS(void) {
	if (loadBIOS(biosSpaceCrystal, cfg.crystalBiosPath, sizeof(biosSpaceCrystal))) {
		g_BIOSBASE_CRYSTAL = biosSpaceCrystal;
		return 1;
	}
	g_BIOSBASE_CRYSTAL = NULL;
	return 0;
}

static bool selectBios(char *dest, const char *fileTypes) {
	ui10();
	const char *biosName = browseForFileType(fileTypes);
	backOutOfMenu();

	if (biosName) {
		strlcpy(dest, currentDir, FILEPATH_MAX_LENGTH);
		strlcat(dest, "/", FILEPATH_MAX_LENGTH);
		strlcat(dest, biosName, FILEPATH_MAX_LENGTH);
		return true;
	}
	return false;
}

void selectBnWBios() {
	if (selectBios(cfg.monoBiosPath, ".ws.rom.zip")) {
		loadBnWBIOS();
	}
}

void selectColorBios() {
	if (selectBios(cfg.colorBiosPath, ".ws.wsc.rom.zip")) {
		loadColorBIOS();
	}
}

void selectCrystalBios() {
	if (selectBios(cfg.crystalBiosPath, ".ws.wsc.rom.zip")) {
		loadCrystalBIOS();
	}
}

void selectIPS() {
	pauseEmulation = true;
	ui10();
	const char *ipsName = browseForFileType(".ips");
	if (ipsName && patchRom((void *)romSpacePtr, ipsName, gRomSize)) {
		dspicoRomCacheInvalidate();
		checkMachine();
		loadCart();
		setupEmuBackground();
	}
	backOutOfMenu();
}
