#ifndef INIT_H
#define INIT_H

void setInitPhaseComplete(void);
void closeKeyboardIfOpened(void);

void Reset(void);
unsigned int getIopResetGeneration(void);
void loadUsbModules(void);
int ensureUsbKeyboardReady(void);
#ifdef DS34
void loadDs34InputModules(void);
#endif
int setupPowerOff(void);
void pollPowerOff(void);
void stopConsoleServices(void);
void closeAllAndPoweroff(void);
#ifdef DVRP
int loadPsxRemoteModules(void);
#ifndef NO_IOP_RESET
int resetPsxFormatIop(int reload);
#endif
#endif
void startKbd(void);
void ensureCoreIoStackReady(void);
void ensureMemoryCardPortAccessible(int port);
void rebootIopAndReloadCoreStack(void);
void rebootIopAndReloadCoreStackSilent(void);
int rebootIopAndLoadDeviceStackForPath(const char *path);
int loadSecrSifModule(void);
int prepareExploitSignerIop(void);

#ifdef ETH
void loadNetModules(void);
#endif
int reloadNetworkModulesIfNeeded(void);
#ifdef FTP_SERVER
#define FTP_SERVER_NAME "FTP Server"
enum { FTP_NO_HDD = 1, FTP_DVR = 2, FTP_XFROM = 4 };
int prepareFtpDevices(void);
int ftpSessionActive(void);
void runFtpServer(char *message);
int ftpRequestPowerOff(void);
#endif

#endif
