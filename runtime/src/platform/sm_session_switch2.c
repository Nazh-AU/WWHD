#include <switch.h>
#include <stdio.h>

extern u32 __nx_applet_type;
extern void __libnx_init_time(void);
extern void __libnx_init_cwd(void);
extern bool __libnx_hosversion_is_set(void);
extern void __nx_win_init(void) __attribute__((weak));
extern void userAppInit(void) __attribute__((weak));

void __appInit(void)
{
	Result rc = smInitialize();
	if (R_FAILED(rc))
		diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_SM));
	// (local, quit to hbmenu) the loader's own sm session is kept, as KaiKart and Dusklight keep it: kaiHEN's loader
	// gives each program a session of its own on HEN's SM proxy (ounce-hbloader prepareConfig), which it may close at exit

	if (!__libnx_hosversion_is_set() && R_SUCCEEDED(setsysInitialize()))
	{
		SetSysFirmwareVersion fw;
		if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
			hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
		setsysExit();
	}

	rc = appletInitialize();
	if (R_FAILED(rc))
		diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_AM));

	if (__nx_applet_type != AppletType_None)
	{
		rc = hidInitialize();
		if (R_FAILED(rc))
			diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_HID));
	}

	rc = timeInitialize();
	if (R_FAILED(rc))
		diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_Time));
	__libnx_init_time();

	rc = fsInitialize();
	if (R_FAILED(rc))
		diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_FS));
	fsdevMountSdmc();
	__libnx_init_cwd();

	if (__nx_win_init)
		__nx_win_init();
	if (userAppInit)
		userAppInit();
}
