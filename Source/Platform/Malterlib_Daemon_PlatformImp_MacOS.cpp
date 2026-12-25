// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Daemon/Daemon>
#include <CoreFoundation/CoreFoundation.h>
#include <sys/signal.h>
#include <bsm/audit.h>
#include <bsm/audit_session.h> // SDKs before macOS 26 define the session flags for ai_flags here
#include <ServiceManagement/ServiceManagement.h>
#include <Mib/Process/ProcessLaunch>
#include <Mib/Core/PlatformSpecific/MacOSQualityOfService>
#include <Mib/Core/PlatformSpecific/PosixSignal>

namespace NMib::NDaemon
{
	void fg_RunDaemonStatusApp
		(
			NFunction::TCFunction<void ()> const &_fPause
			, NFunction::TCFunction<void ()> const &_fResume
			, NStr::CStr const &_DaemonName
			, NContainer::CByteVector const &_IconData
			, bool _bRunningAsDaemon
		)
	;
	void fg_CancelRunDaemonStatusApp();

	struct CDaemon::CDetails
	{
		CDetails(CDaemon *_pOwner);
		~CDetails();

		static NStr::CStr fs_GetFullDaemonName(CDaemonParams const &_Params);
		static NStr::CStr fs_GetPlistFilename(CDaemonParams const &_Params);
		static NStr::CStr fs_GetLaunchdMode(EDaemonMode _Mode);
		static NStr::CStr fs_GetPlistDirectory(EDaemonMode _Mode);
		static NStr::CStr fs_GetPlistPath(CDaemonParams const &_Params);
		static int fs_SystemCall(NStr::CStr const &_Target, NStr::CStr const &_Parameters, NStr::CStr *_pResult = nullptr, NStr::CStr *_pError = nullptr);
		static int fs_GetHighestSecondColumnValue(NStr::CStr &_Data);
		bool f_PrepareUserAndGroup(CDaemonParams const &_Params);
		static void fs_SigTermHandler(int const _Signal);
		EActionResult f_Run();
		static void fs_CancelDaemonStatusHandler(int const _Signal);
		EActionResult f_RunAsProgram(bool _bDebug);
		EActionResult f_Start();
		EActionResult f_Stop(bool _bWait);
		EActionResult f_Restart(bool _bWait);
		void f_SetDictionaryValue(CFMutableDictionaryRef &_pDict, NStr::CStr const &_Key, int _Value);
		void f_SetDictionaryValue(CFMutableDictionaryRef &_pDict, NStr::CStr const &_Key, NStr::CStr const &_Value);
		void f_SetDictionaryValue(CFMutableDictionaryRef &_pDict, NStr::CStr const &_Key, NContainer::TCVector<NStr::CStr> const &_Values);
		CFDictionaryRef f_CreateDictionaryFromParams(CDaemonParams const &_Params, bool _bDisabled = false);
		EActionResult f_Add(bool _bCheckForExisting);
		EActionResult f_Remove();
		EActionResult f_Update();
		EActionResult f_Exists(bool &_bExists) const;
		bool f_IsShutdown() const;
		void f_ReportInformation(NStr::CStr const &_Heading, NStr::CStr const &_Message) const;
		void f_ReportError(NStr::CStr const &_Message) const;
		EReportError f_ReportErrorYesNo(NStr::CStr const &_Message, EReportError _Default) const;

	protected:
		void fp_DaemonResume();
		void fp_DaemonPause();
		void fp_DaemonCreate();
		void fp_DaemonDestroy();

		static CDetails *msp_pThis;

		NThread::CEvent mp_InterruptedEvent;
		CDaemon *mp_pOwner;
		NStorage::TCUniquePointer<CDaemonImp> mp_pImp;

	private:
		bool fp_CheckParamsSupported() const;
		bool fp_IsPlistThisExecutable(NStr::CStr const &_LaunchFilePath) const;
	};

	CDaemon::CDetails::CDetails(CDaemon *_pOwner)
		: mp_pOwner(_pOwner)
	{
		if (msp_pThis)
			DMibError("You cannot have two services running in the same process at once");
		else
			msp_pThis = this;
	}

	CDaemon::CDetails::~CDetails()
	{
		msp_pThis = nullptr;
	}

	NStr::CStr CDaemon::CDetails::fs_GetFullDaemonName(CDaemonParams const &_Params)
	{
		return NStr::CStr::CFormat(CDaemon::fs_GetUniquePrefix() + ".{}") << _Params.f_GetDaemonName();
	}

	NStr::CStr CDaemon::CDetails::fs_GetPlistFilename(CDaemonParams const &_Params)
	{
		return fs_GetFullDaemonName(_Params) + ".plist";
	}

	NStr::CStr CDaemon::CDetails::fs_GetLaunchdMode(EDaemonMode _Mode)
	{
		if (_Mode == EDaemonMode_LocalUser)
			return "Aqua";
		else if (_Mode == EDaemonMode_AllUsers)
			return "Aqua";
		else
			return "System";
	}

	NStr::CStr CDaemon::CDetails::fs_GetPlistDirectory(EDaemonMode _Mode)
	{
		if (_Mode == EDaemonMode_LocalUser)
			return NStr::CStr::CFormat("{}/Library/LaunchAgents") << NSys::NFile::fg_GetUserHomeDirectory();
		else if (_Mode == EDaemonMode_AllUsers)
			return NStr::CStr("/Library/LaunchAgents");
		else
			return NStr::CStr("/Library/LaunchDaemons");
	}

	NStr::CStr CDaemon::CDetails::fs_GetPlistPath(CDaemonParams const &_Params)
	{
		NStr::CStr LaunchFileDirectory = fs_GetPlistDirectory(_Params.f_GetDaemonMode());
		return LaunchFileDirectory / fs_GetPlistFilename(_Params);
	}

	int CDaemon::CDetails::fs_SystemCall(NStr::CStr const &_Target, NStr::CStr const &_Parameters, NStr::CStr *_pResult, NStr::CStr *_pError)
	{
		uint32 ExitCode = 66;

		NMib::NProcess::CProcessLaunchParams Params;
		Params.m_Target = _Target;
		Params.m_Parameters = _Parameters;

		Params.m_bShowLaunched = false;
		Params.m_bStdOutPID = true;
		Params.m_bMergeEnvironment = false;
		Params.m_Environment["Dummy"];

		Params.m_bMakeEffectiveUserReal = true;
		Params.m_bMakeEffectiveGroupReal = true;

		Params.m_fOnStateChange = [&](NMib::NProcess::CProcessLaunchStateChangeVariant const &_State, fp64 _TimeSinceStart)
			{
				switch (_State.f_GetTypeID())
				{
				case NMib::NProcess::EProcessLaunchState_Exited:
					{
						NMib::fg_Volatile(ExitCode) = _State.f_Get<NMib::NProcess::EProcessLaunchState_Exited>();
					}
					break;
				case NMib::NProcess::EProcessLaunchState_LaunchFailed:
					{
						*_pError += _State.f_Get<NMib::NProcess::EProcessLaunchState_LaunchFailed>();
						*_pError += "\n";
					}
					break;
				case NMib::NProcess::EProcessLaunchState_Launched: break;
				}
			}
		;

		Params.m_fOnOutput = [&](NMib::NProcess::EProcessLaunchOutputType _OutputType, NMib::NStr::CStr const &_Output)
			{
				if (_pResult && _OutputType == NMib::NProcess::EProcessLaunchOutputType_StdOut)
					*_pResult += _Output;
				else
					*_pError += _Output;
			}
		;

		{
			if (_pResult)
				_pResult->f_Clear();
			if (_pError)
				_pError->f_Clear();
			NMib::NProcess::CProcessLaunch Launcher(Params, NMib::NProcess::EProcessLaunchCloseFlag_BlockOnExit);
		}

		return ExitCode;
	}

	int CDaemon::CDetails::fs_GetHighestSecondColumnValue(NStr::CStr &_Data)
	{
		int Value = 0;
		while (!_Data.f_IsEmpty())
		{
			int NewLinePos = _Data.f_FindReverse("\n");
			if (NewLinePos == -1)
				break;
			_Data = _Data.f_Left(NewLinePos);
			int SpacePos = _Data.f_FindReverse(" ");
			NStr::CStr ValueString = _Data.f_Right(_Data.f_GetLen() - SpacePos - 1);
			int NewValue = ValueString.f_ToInt();
			if (NewValue > Value)
				Value = NewValue;
		}
		return Value;
	}

	bool CDaemon::CDetails::f_PrepareUserAndGroup(CDaemonParams const &_Params)
	{
		NStr::CStr StdOut, StdErr;
		int GID, UID;

		NStr::CStr GroupName = _Params.f_GetRunAsGroup();
		NStr::CStr UserName = _Params.f_GetRunAsUser();

		// Create group if not exists
		if (GroupName.f_IsEmpty())
			GroupName = "daemon";

		if (UserName.f_IsEmpty())
			UserName = "daemon";

		NStr::CStr ReturnGID;

		try
		{
			if (!NSys::fg_UserManagement_GroupExists(GroupName, ReturnGID))
				NSys::fg_UserManagement_CreateGroup(GroupName, ReturnGID);
		}
		catch (NMib::NException::CException &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Exception when creating group named {} error {}") << GroupName << _Exception.f_GetErrorStr());

			return false;
		}

		GID = ReturnGID.f_ToInt(-1);

		if (GID == -1)
		{
			f_ReportError(NStr::CStr::CFormat("Group {} is invalid") << GroupName);
			return false;
		}

		// Create user if not exists

		NStr::CStr ReturnUID;

		try
		{
			if (!NSys::fg_UserManagement_UserExists(UserName, ReturnUID))
				NSys::fg_UserManagement_CreateUser(GroupName, UserName, "", UserName, _Params.f_GetRootDirectory(), ReturnUID, NSys::EUserManagementCreateUserFlag_None);
		}
		catch (NMib::NException::CException &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Unable to create user named {} error {}") << UserName << _Exception.f_GetErrorStr());
			return false;
		}

		UID = ReturnUID.f_ToInt(-1);

		if (UID == -1)
		{
			f_ReportError(NStr::CStr::CFormat("User {} is invalid") << UserName);
			return false;
		}

		try
		{
			NFile::CFile::fs_SetOwner(_Params.f_GetRootDirectory(), UserName);
			NFile::CFile::fs_SetGroup(_Params.f_GetRootDirectory(), GroupName);
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to set permissions on daemon directory: {}") << _Exception.f_GetErrorStr());
			if (NMib::NProcess::NPlatform::fg_Process_GetElevation() == NMib::NProcess::EProcessElevation_IsNotElevated)
				mp_pOwner->f_ReportError("Perhaps you need to use sudo?");
			return false;
		}

		return true;
	}

	void CDaemon::CDetails::fs_SigTermHandler(int const _Signal)
	{
		sigset_t WaitSet;
		sigset_t OldSet;
		sigemptyset(&WaitSet);
		sigaddset(&WaitSet, SIGTERM);
		sigaddset(&WaitSet, SIGINT);
		pthread_sigmask(SIG_BLOCK, &WaitSet, &OldSet);

		auto Cleanup = g_OnScopeExit / [&]
			{
				pthread_sigmask(SIG_SETMASK, &OldSet, nullptr);
			}
		;

		msp_pThis->mp_InterruptedEvent.f_SetSignaled();
	}

	EActionResult CDaemon::CDetails::f_Run()
	{
		if (mp_pOwner->mp_Params.f_GetAlwaysRunStatusApp())
			return f_RunAsProgram(false);

		mp_InterruptedEvent.f_ResetSignaled();

		auto fSigterm = NPlatform::fg_SetSignalHandler(SIGTERM, fs_SigTermHandler);
		auto fSigint = NPlatform::fg_SetSignalHandler(SIGINT, fs_SigTermHandler);

		auto Cleanup = g_OnScopeExit / [&]
			{
				NPlatform::fg_SetSignalHandler(SIGTERM, fSigterm);
				NPlatform::fg_SetSignalHandler(SIGINT, fSigint);
			}
		;

		fp_DaemonCreate();

		mp_InterruptedEvent.f_Wait();

		fp_DaemonDestroy();

		return EActionResult_Success;
	}

	void CDaemon::CDetails::fs_CancelDaemonStatusHandler(int const _Signal)
	{
		sigset_t WaitSet;
		sigset_t OldSet;
		sigemptyset(&WaitSet);
		sigaddset(&WaitSet, SIGTERM);
		sigaddset(&WaitSet, SIGINT);
		pthread_sigmask(SIG_BLOCK, &WaitSet, &OldSet);

		auto Cleanup = g_OnScopeExit / [&]
			{
				pthread_sigmask(SIG_SETMASK, &OldSet, nullptr);
			}
		;

		fg_CancelRunDaemonStatusApp();
	}

	EActionResult CDaemon::CDetails::f_RunAsProgram(bool _bDebug)
	{
		if (!_bDebug && !mp_pOwner->mp_Params.f_GetAlwaysRunStatusApp())
			return f_Run();

		auto fSigterm = NPlatform::fg_SetSignalHandler(SIGTERM, fs_CancelDaemonStatusHandler);
		auto fSigint = NPlatform::fg_SetSignalHandler(SIGINT, fs_CancelDaemonStatusHandler);

		auto Cleanup = g_OnScopeExit / [&]
			{
				NPlatform::fg_SetSignalHandler(SIGTERM, fSigterm);
				NPlatform::fg_SetSignalHandler(SIGINT, fSigint);
			}
		;

		fp_DaemonCreate();

		NContainer::CByteVector IconData;
		if (mp_pOwner->mp_Params.f_GetNativeHandle())
		{
			NContainer::CByteVector *pIconData = static_cast<NContainer::CByteVector *>(mp_pOwner->mp_Params.f_GetNativeHandle());
			if (pIconData)
				IconData = *pIconData;
		}

		if (mp_pOwner->mp_Params.f_GetCanPause())
		{
			fg_RunDaemonStatusApp
				(
					[&]()
					{
						fp_DaemonPause();
					}
					, [&]()
					{
						fp_DaemonResume();
					}
					, mp_pOwner->mp_Params.f_GetDaemonDisplayName()
					, IconData
					, NMib::fg_GetSys()->f_GetRunningAsDaemon()
				)
			;
		}
		else
			fg_RunDaemonStatusApp(nullptr, nullptr, mp_pOwner->mp_Params.f_GetDaemonDisplayName(), IconData, NMib::fg_GetSys()->f_GetRunningAsDaemon());

		fp_DaemonDestroy();

		return EActionResult_Success;
	}

	EActionResult CDaemon::CDetails::f_Start()
	{
		if (!fp_CheckParamsSupported())
			return EActionResult_Failure;
		bool bResult = false;
		NStr::CStr Result;
		NStr::CStr Error;

		NStr::CStr LaunchFilePath = fs_GetPlistPath(mp_pOwner->mp_Params);
		try
		{
			if (!NFile::CFile::fs_FileExists(LaunchFilePath, NFile::EFileAttrib_File))
			{
				f_ReportError(NStr::CStr::CFormat("Daemon file does not exist: {}") << fs_GetPlistPath(mp_pOwner->mp_Params));
				return EActionResult_Failure;
			}
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Failed to check for existing daemon file: {}") << _Exception.f_GetErrorStr());
			return EActionResult_Failure;
		}

		{
			NStr::CStr ListResult;
			NStr::CStr ListError;

			NStr::CStr Command = NProcess::CProcessLaunchParams::fs_GetParams({"list", fs_GetFullDaemonName(mp_pOwner->mp_Params)});
			fs_SystemCall("/bin/launchctl", Command, &ListResult, &ListError);

			// The label and the arguments of the daemon can contain PID too
			uint32 Pid = 0;
			for (auto &Line : ListResult.f_SplitLine<true>())
			{
				auto TrimmedLine = Line.f_Trim();
				(NStr::CStr::CParse("\"PID\" = {};") >> Pid).f_Parse(TrimmedLine);
			}

			if (Pid)
			{
				// The daemon is already running
				return EActionResult_Success;
			}

			if (ListResult.f_Find(NStr::CStr(NStr::CStr::CFormat("\"Label\" = \"{}\";") << fs_GetFullDaemonName(mp_pOwner->mp_Params))) != -1)
			{
				// launchd keeps a daemon that exited loaded and waits before it starts it again. Loading it again fails.
				Command = NProcess::CProcessLaunchParams::fs_GetParams({"start", fs_GetFullDaemonName(mp_pOwner->mp_Params)});
				if (fs_SystemCall("/bin/launchctl", Command, &Result, &Error) == 0)
					return EActionResult_Success;

				f_ReportError(NStr::CStr::CFormat("Failed to start the loaded daemon: {}") << Error.f_Trim());
				return EActionResult_Failure;
			}
		}

		// .plist is set to automatically run when loaded
		NStr::CStr Command = NProcess::CProcessLaunchParams::fs_GetParams({"load", LaunchFilePath});
		bResult = fs_SystemCall("/bin/launchctl", Command, &Result, &Error) == 0;

		Error = Error.f_Trim();

		if (!Error.f_IsEmpty() && !Error.f_EndsWith("Operation now in progress"))
		{
			f_ReportError(Error);
			return EActionResult_Failure;
		}
		else if (!bResult)
		{
			f_ReportError("Unknown error starting daemon");
			return EActionResult_Failure;
		}

		return EActionResult_Success;
	}

	EActionResult CDaemon::CDetails::f_Stop(bool _bWait)
	{
		using namespace NStr;

		if (!fp_CheckParamsSupported())
			return EActionResult_Failure;
		if (mp_pOwner->mp_Params.f_GetKeepRunning())
			return EActionResult_Success;

		bool bResult = false;
		NStr::CStr Result;
		NStr::CStr Error;

		{
			NStr::CStr ListResult;
			NStr::CStr ListError;

			NStr::CStr DaemonName = fs_GetFullDaemonName(mp_pOwner->mp_Params);

			NStr::CStr Command = NProcess::CProcessLaunchParams::fs_GetParams({"list", DaemonName});
			fs_SystemCall("/bin/launchctl", Command, &ListResult, &ListError);

			NStr::CStr ExpectedSessionType = "\"LimitLoadToSessionType\" = \"{}\";"_f << fs_GetLaunchdMode(mp_pOwner->mp_Params.f_GetDaemonMode());
			NStr::CStr LoadedLabel = "\"Label\" = \"{}\";"_f << DaemonName;

			bool bFoundLabel = false;
			bool bFoundSessionType = false;
			uint32 Pid = 0;

			for (auto &Line : ListResult.f_SplitLine<true>())
			{
				auto TrimmedLine = Line.f_Trim();
				if (TrimmedLine == LoadedLabel)
					bFoundLabel = true;

				if (TrimmedLine == ExpectedSessionType)
					bFoundSessionType = true;

				(NStr::CStr::CParse("\"PID\" = {};") >> Pid).f_Parse(TrimmedLine);
			}

			if ((Pid == 0 && !bFoundLabel) || !bFoundSessionType)
			{
				// The daemon is not loaded
				return EActionResult_Success;
			}
		}

		// unload command automatically stops the daemon
		NStr::CStr Command = NProcess::CProcessLaunchParams::fs_GetParams({"unload", fs_GetPlistPath(mp_pOwner->mp_Params)});
		bResult = fs_SystemCall("/bin/launchctl", Command, &Result, &Error) == 0;
		Error = Error.f_Trim();

		if (!Error.f_IsEmpty() && !Error.f_EndsWith("Operation now in progress"))
		{
			f_ReportError(Error);
			return EActionResult_Failure;
		}
		else if (!bResult)
		{
			f_ReportError("Unknown error stopping daemon");
			return EActionResult_Failure;
		}

		return EActionResult_Success;
	}

	EActionResult CDaemon::CDetails::f_Restart(bool _bWait)
	{
		EActionResult Result = f_Stop(_bWait);
		if (Result != EActionResult_Success)
			return Result;
		return f_Start();
	}

	void CDaemon::CDetails::f_SetDictionaryValue(CFMutableDictionaryRef &_pDict, NStr::CStr const &_Key, int _Value)
	{
		CFStringRef pKeyStringRef = CFStringCreateWithCString(NULL, _Key.f_GetStr(), kCFStringEncodingUTF8);
		CFNumberRef pValueIntegerRef = CFNumberCreate(NULL, kCFNumberIntType, &_Value);
		CFDictionarySetValue(_pDict, pKeyStringRef, pValueIntegerRef);
		CFRelease(pKeyStringRef);
		CFRelease(pValueIntegerRef);
	}

	void CDaemon::CDetails::f_SetDictionaryValue(CFMutableDictionaryRef &_pDict, NStr::CStr const &_Key, NStr::CStr const &_Value)
	{
		CFStringRef pKeyStringRef = CFStringCreateWithCString(NULL, _Key.f_GetStr(), kCFStringEncodingUTF8);
		CFStringRef pValueStringRef = CFStringCreateWithCString(NULL, _Value.f_GetStr(), kCFStringEncodingUTF8);
		CFDictionarySetValue(_pDict, pKeyStringRef, pValueStringRef);
		CFRelease(pKeyStringRef);
		CFRelease(pValueStringRef);
	}

	void CDaemon::CDetails::f_SetDictionaryValue(CFMutableDictionaryRef &_pDict, NStr::CStr const &_Key, NContainer::TCVector<NStr::CStr> const &_Values)
	{
		CFStringRef pKeyStringRef = CFStringCreateWithCString(NULL, _Key.f_GetStr(), kCFStringEncodingUTF8);

		CFMutableArrayRef pArrayRef = CFArrayCreateMutable(NULL, _Values.f_GetLen(), &kCFTypeArrayCallBacks);

		for (NStr::CStr const &Value : _Values)
		{
			CFStringRef pValueStringRef = CFStringCreateWithCString(NULL, Value.f_GetStr(), kCFStringEncodingUTF8);
			CFArrayAppendValue(pArrayRef, pValueStringRef);
			CFRelease(pValueStringRef);
		}

		CFDictionarySetValue(_pDict, pKeyStringRef, pArrayRef);
		CFRelease(pKeyStringRef);
		CFRelease(pArrayRef);
	}

	CFDictionaryRef CDaemon::CDetails::f_CreateDictionaryFromParams(CDaemonParams const &_Params, bool _bDisabled)
	{
		CFMutableDictionaryRef pDict = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

		f_SetDictionaryValue(pDict, "Label", NStr::CStr::CFormat(CDaemon::fs_GetUniquePrefix() + ".{}") << _Params.f_GetDaemonName());
		NContainer::TCVector<NStr::CStr> ProgramArguments;
		// We write executable as arguments as Launchd seems to be broken in this regard, it has to have executable as argument or none will be sent
		ProgramArguments.f_Insert(_Params.f_GetExecutablePath());
		ProgramArguments.f_Insert("-Service");
		if (_Params.f_GetDisableWriteDaemon())
			ProgramArguments.f_Insert(_Params.f_GetDaemonName());
		f_SetDictionaryValue(pDict, "ProgramArguments", ProgramArguments);
		CFDictionarySetValue(pDict, CFSTR("KeepAlive"), kCFBooleanTrue);
		CFDictionarySetValue(pDict, CFSTR("RunAtLoad"), kCFBooleanTrue);
		// f_SetDictionaryValue(pDict, "ExitTimeOut", 0);	// Disable timeout, this seems to have broken on Yosemite
		f_SetDictionaryValue(pDict, "ExitTimeOut", _Params.f_GetMaxShutdownSeconds());

		int RelativePriority;
		NStr::CStr ProcessType;
		switch (NMib::NPlatform::fg_PriorityToQualityOfService(_Params.f_GetExecutionPriority(), RelativePriority))
		{
		case QOS_CLASS_USER_INTERACTIVE: ProcessType = "Interactive"; break;
		case QOS_CLASS_USER_INITIATED: break;
		case QOS_CLASS_DEFAULT: break;
		case QOS_CLASS_UTILITY: break;
		case QOS_CLASS_UNSPECIFIED: break;
		case QOS_CLASS_BACKGROUND: ProcessType = "Background"; break;
		}

		if (ProcessType)
			f_SetDictionaryValue(pDict, "ProcessType", ProcessType);

		if (!_Params.f_GetRunAsUser().f_IsEmpty())
			f_SetDictionaryValue(pDict, "UserName", _Params.f_GetRunAsUser());

		if (!_Params.f_GetRunAsGroup().f_IsEmpty())
			f_SetDictionaryValue(pDict, "GroupName", _Params.f_GetRunAsGroup());

		if (_bDisabled)
			CFDictionarySetValue(pDict, CFSTR("Disabled"), kCFBooleanTrue);

		return pDict;
	}

	bool CDaemon::CDetails::fp_IsPlistThisExecutable(NStr::CStr const &_LaunchFilePath) const
	{
		bool bThisExecutable = false;

		NContainer::CByteVector LaunchFileContents = NFile::CFile::fs_ReadFile(_LaunchFilePath);
		CFDataRef pXmlData = CFDataCreate(NULL, LaunchFileContents.f_GetArray(), LaunchFileContents.f_GetLen());
		DMibDeprecatedSuppressStart
		CFPropertyListRef pPropertyList = CFPropertyListCreateFromXMLData(NULL, pXmlData, kCFPropertyListImmutable, NULL);
		DMibDeprecatedSuppressStop
		CFRelease(pXmlData);

		if (pPropertyList)
		{
			CFArrayRef pArguments = (CFArrayRef)CFDictionaryGetValue((CFDictionaryRef)pPropertyList, CFSTR("ProgramArguments"));
			if (pArguments)
			{
				CFStringRef pExec = (CFStringRef)CFArrayGetValueAtIndex(pArguments, 0);
				if (pExec)
				{
					CFStringRef pExecPath = CFStringCreateWithCString(NULL, mp_pOwner->mp_Params.f_GetExecutablePath().f_GetStr(), kCFStringEncodingUTF8);

					if (CFStringCompare(pExecPath, pExec, kCFCompareCaseInsensitive) == kCFCompareEqualTo)
						bThisExecutable = true;
					else
						f_ReportError(NStr::CStr::CFormat("Daemon name is already in use: {}") << _LaunchFilePath);

					CFRelease(pExecPath);
				}
				else
					f_ReportError(NStr::CStr::CFormat("Invalid daemon file: {}") << _LaunchFilePath);
			}
			else
				f_ReportError(NStr::CStr::CFormat("Invalid daemon file: {}") << _LaunchFilePath);

			CFRelease(pPropertyList);
		}
		else
			f_ReportError(NStr::CStr::CFormat("Invalid daemon file: {}") << _LaunchFilePath);

		return bThisExecutable;
	}

	EActionResult CDaemon::CDetails::f_Add(bool _bCheckForExisting)
	{
		if (!fp_CheckParamsSupported())
			return EActionResult_Failure;
		NStr::CStr LaunchFileDirectory = fs_GetPlistDirectory(mp_pOwner->mp_Params.f_GetDaemonMode());
		NStr::CStr LaunchFilePath = NStr::CStr::CFormat("{}/{}") << LaunchFileDirectory << fs_GetPlistFilename(mp_pOwner->mp_Params);

		if (_bCheckForExisting)
		{
			try
			{
				if (NFile::CFile::fs_FileExists(LaunchFilePath, NFile::EFileAttrib_File))
					return fp_IsPlistThisExecutable(LaunchFilePath) ? EActionResult_Success : EActionResult_Failure;
			}
			catch (NFile::CExceptionFile const &_Exception)
			{
				f_ReportError(NStr::CStr::CFormat("Failed to check for existing file: {}") << _Exception.f_GetErrorStr());
				return EActionResult_Failure;
			}
		}

		bool bAlreadyExists = false;
		EActionResult Result = f_Exists(bAlreadyExists);
		if (Result != EActionResult_Success)
			return Result;

		if (bAlreadyExists)
		{
			mp_pOwner->f_ReportError("Daemon already exists, remove it manually with --daemon-remove before trying to add again.");
			return EActionResult_Failure;
		}

		CFPropertyListRef pPropertyList = f_CreateDictionaryFromParams(mp_pOwner->mp_Params);
		DMibDeprecatedSuppressStart
		CFDataRef pXmlData = CFPropertyListCreateXMLData(NULL, pPropertyList);
		DMibDeprecatedSuppressStop
		NContainer::CByteVector Data;
		Data.f_Insert((uint8 const *)CFDataGetBytePtr(pXmlData), CFDataGetLength(pXmlData));

		CFRelease(pPropertyList);
		CFRelease(pXmlData);

		if ((!mp_pOwner->mp_Params.f_GetRunAsUser().f_IsEmpty() || !mp_pOwner->mp_Params.f_GetRunAsGroup().f_IsEmpty()) && !f_PrepareUserAndGroup(mp_pOwner->mp_Params))
			return EActionResult_Failure;

		try
		{
			NStr::CStr Error;
			if (!mp_pOwner->mp_Params.f_GetDisableWriteDaemon() && !mp_pOwner->mp_Params.f_WriteDaemonModeFile(Error))
				f_ReportError(NStr::CStr::CFormat("Failed to write daemon mode file: {}") << Error);

			if (!NFile::CFile::fs_FileExists(LaunchFileDirectory, NFile::EFileAttrib_Directory))
				NFile::CFile::fs_CreateDirectory(LaunchFileDirectory);

			NFile::CFile PlistFile(LaunchFilePath, NFile::EFileOpen_Write);
			PlistFile.f_Write(Data.f_GetArray(), Data.f_GetLen());
			PlistFile.f_Close();

			f_ReportInformation("Add Daemon", NStr::CStr::CFormat("Successfully installed daemon at {}") << LaunchFilePath);
			return EActionResult_Success;
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Failed to install daemon at {}: {}") << LaunchFilePath << _Exception.f_GetErrorStr());
		}

		return EActionResult_Failure;
	}

	EActionResult CDaemon::CDetails::f_Remove()
	{
		if (!fp_CheckParamsSupported())
			return EActionResult_Failure;

		{
			try
			{
				// This will set disabled to true, to prevent a situation where the daemon is unloaded
				// but the plist is not deleted (eg with the helper config tool). This prevents a console warning when
				// the user restarts their machine.

				NStr::CStr LaunchFileDirectory = fs_GetPlistDirectory(mp_pOwner->mp_Params.f_GetDaemonMode());
				NStr::CStr LaunchFilePath = NStr::CStr::CFormat("{}/{}") << LaunchFileDirectory << fs_GetPlistFilename(mp_pOwner->mp_Params);

				if (NFile::CFile::fs_FileExists(LaunchFilePath, NFile::EFileAttrib_File))
				{
					CFPropertyListRef pPropertyList = f_CreateDictionaryFromParams(mp_pOwner->mp_Params, true);
					DMibDeprecatedSuppressStart
					CFDataRef pXmlData = CFPropertyListCreateXMLData(NULL, pPropertyList);
					DMibDeprecatedSuppressStop
					NContainer::CByteVector Data;
					Data.f_Insert((uint8 const *)CFDataGetBytePtr(pXmlData), CFDataGetLength(pXmlData));

					CFRelease(pPropertyList);
					CFRelease(pXmlData);

					NFile::CFile PlistFile(LaunchFilePath, NFile::EFileOpen_Write);
					PlistFile.f_Write(Data.f_GetArray(), Data.f_GetLen());
					PlistFile.f_Close();
				}
			}
			catch (NMib::NFile::CExceptionFile const &)
			{
				// Failure here doesn't matter, just continue.
			}
		}

		if (f_Stop(true) == EActionResult_Failure)
			return EActionResult_Failure;

		NStr::CStr LaunchFileDirectory = fs_GetPlistDirectory(mp_pOwner->mp_Params.f_GetDaemonMode());
		NStr::CStr LaunchFilePath = NStr::CStr::CFormat("{}/{}") << LaunchFileDirectory << fs_GetPlistFilename(mp_pOwner->mp_Params);

		try
		{
			if (!NFile::CFile::fs_FileExists(LaunchFilePath, NFile::EFileAttrib_File))
			{
				f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Daemon is not installed at '{}' so it has not been removed") << LaunchFilePath);
				return EActionResult_Success;
			}
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Failed to check for existing file: {}") << _Exception.f_GetErrorStr());
		}

		try
		{
			NFile::CFile::fs_DeleteFile(LaunchFilePath);
			NStr::CStr Error;
			if (!mp_pOwner->mp_Params.f_RemoveDaemonModeFile(Error))
				f_ReportError(NStr::CStr::CFormat("Failed to remove daemon mode file: {}") << Error);

			f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Successfully removed daemon from {}") << LaunchFilePath);
			return EActionResult_Success;
		}
		catch (NFile::CExceptionFile &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Failed to remove daemon at {}: {}\nPerhaps you need to use sudo?") << LaunchFilePath << _Exception.f_GetErrorStr());
		}

		return EActionResult_Failure;
	}

	EActionResult CDaemon::CDetails::f_Update()
	{
		if (!fp_CheckParamsSupported())
			return EActionResult_Failure;

		NStr::CStr LaunchFilePath = fs_GetPlistPath(mp_pOwner->mp_Params);

		try
		{
			if (!NFile::CFile::fs_FileExists(LaunchFilePath, NFile::EFileAttrib_File))
			{
				f_ReportError(NStr::CStr::CFormat("Daemon file does not exist: {}") << LaunchFilePath);
				return EActionResult_Failure;
			}

			if (!fp_IsPlistThisExecutable(LaunchFilePath))
				return EActionResult_Failure;

			NContainer::CByteVector LaunchFileContents = NFile::CFile::fs_ReadFile(LaunchFilePath);
			CFDataRef pOldXmlData = CFDataCreate(NULL, LaunchFileContents.f_GetArray(), LaunchFileContents.f_GetLen());
			DMibDeprecatedSuppressStart
			CFPropertyListRef pPropertyList = CFPropertyListCreateFromXMLData(NULL, pOldXmlData, kCFPropertyListMutableContainers, NULL);
			DMibDeprecatedSuppressStop
			CFRelease(pOldXmlData);

			auto CleanupPropertyList = g_OnScopeExit / [&]
				{
					if (pPropertyList)
						CFRelease(pPropertyList);
				}
			;

			if (!pPropertyList || CFGetTypeID(pPropertyList) != CFDictionaryGetTypeID())
			{
				f_ReportError(NStr::CStr::CFormat("Invalid daemon file: {}") << LaunchFilePath);
				return EActionResult_Failure;
			}

			CFMutableDictionaryRef pDict = (CFMutableDictionaryRef)pPropertyList;
			f_SetDictionaryValue(pDict, "ExitTimeOut", mp_pOwner->mp_Params.f_GetMaxShutdownSeconds());

			DMibDeprecatedSuppressStart
			CFDataRef pXmlData = CFPropertyListCreateXMLData(NULL, pPropertyList);
			DMibDeprecatedSuppressStop
			NContainer::CByteVector Data;
			Data.f_Insert((uint8 const *)CFDataGetBytePtr(pXmlData), CFDataGetLength(pXmlData));
			CFRelease(pXmlData);

			// Without attributes, opening a file for writing resets its permissions
			NFile::EFileAttrib Attributes = NFile::CFile::fs_GetAttributes(LaunchFilePath) | NFile::EFileAttrib_UnixAttributesValid;
			NFile::CFile PlistFile;
			PlistFile.f_Open(LaunchFilePath, NFile::EFileOpen_Write, Attributes);
			PlistFile.f_Write(Data.f_GetArray(), Data.f_GetLen());
			PlistFile.f_Close();
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Failed to update daemon at {}: {}\nPerhaps you need to use sudo?") << LaunchFilePath << _Exception.f_GetErrorStr());
			return EActionResult_Failure;
		}

		f_ReportInformation("Update Daemon", NStr::CStr::CFormat("Successfully updated daemon at {}") << LaunchFilePath);
		return EActionResult_Success;
	}

	EActionResult CDaemon::CDetails::f_Exists(bool &_bExists) const
	{
		if (!fp_CheckParamsSupported())
			return EActionResult_Failure;
		_bExists = false;
		NStr::CStr LaunchFileDirectory = fs_GetPlistDirectory(mp_pOwner->mp_Params.f_GetDaemonMode());
		NStr::CStr LaunchFilePath = NStr::CStr::CFormat("{}/{}") << LaunchFileDirectory << fs_GetPlistFilename(mp_pOwner->mp_Params);

		try
		{
			if (NFile::CFile::fs_FileExists(LaunchFilePath, NFile::EFileAttrib_File))
				_bExists = true;
			return EActionResult_Success;
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			f_ReportError(NStr::CStr::CFormat("Failed to check for existing file: {}") << _Exception.f_GetErrorStr());
		}

		return EActionResult_Failure;
	}

	bool CDaemon::CDetails::f_IsShutdown() const
	{
		return false;
	}

	void CDaemon::CDetails::f_ReportInformation(NStr::CStr const &_Heading, NStr::CStr const &_Message) const
	{
		mp_pOwner->f_GetDaemonParams().f_ReportInformation(_Heading, _Message);
	}

	void CDaemon::CDetails::f_ReportError(NStr::CStr const &_Message) const
	{
		mp_pOwner->f_GetDaemonParams().f_ReportError(_Message);
	}

	EReportError CDaemon::CDetails::f_ReportErrorYesNo(NStr::CStr const &_Message, EReportError _Default) const
	{
		return mp_pOwner->f_GetDaemonParams().f_ReportErrorYesNo(_Message, _Default);
	}

	void CDaemon::CDetails::fp_DaemonResume()
	{
		if (mp_pImp)
			mp_pImp->f_DaemonResume();
	}

	void CDaemon::CDetails::fp_DaemonPause()
	{
		if (mp_pImp)
			mp_pImp->f_DaemonPause();
	}

	void CDaemon::CDetails::fp_DaemonCreate()
	{
		mp_pImp = mp_pOwner->f_GetDaemonParams().f_ImplementationFactory();
	}

	void CDaemon::CDetails::fp_DaemonDestroy()
	{
		if (mp_pImp)
			mp_pImp = nullptr;
	}

	bool CDaemon::CDetails::fp_CheckParamsSupported() const
	{
		auto &Params = mp_pOwner->mp_Params;
		bool bRet = true;
		if (!Params.f_GetDaemonGroup().f_IsEmpty())
		{
			mp_pOwner->f_ReportError("Daemon groups are not supported on this platform");
			bRet = false;
		}
		if (Params.f_GetInteractive())
		{
			mp_pOwner->f_ReportError("Interactive services are not supported on this platform");
			bRet = false;
		}

		if (!Params.f_GetDaemonDependencies().f_IsEmpty())
		{
			mp_pOwner->f_ReportError("Daemon dependencies are not supported on this platform");
			bRet = false;
		}

		if (Params.f_GetDaemonMode() == EDaemonMode_LocalUser && !(fs_SessionSupportedFeatures() & EDaemonFeature_LocalUserDaemon))
		{
			mp_pOwner->f_ReportError("Local user services (-LocalUser) need the session that holds the graphical login");
			bRet = false;
		}

		return bRet;
	}

	CDaemon::CDetails *CDaemon::CDetails::msp_pThis = nullptr;

	CDaemon::CDaemon(CDaemonParams const &_Params)
		: mp_pDetails(fg_Construct(this))
		, mp_Params(_Params)
	{
	}

	CDaemon::~CDaemon()
	{
	}

	EDaemonFeature CDaemon::fs_SupportedFeatures()
	{
		return EDaemonFeature_GlobalDaemon | EDaemonFeature_AllUsersDaemon | EDaemonFeature_LocalUserDaemon;
	}

	EDaemonFeature CDaemon::fs_SessionSupportedFeatures()
	{
		EDaemonFeature Features = fs_SupportedFeatures();

		// launchctl loads a user agent into the audit session that holds the graphical login and
		// refuses from any other session, such as one sshd started
		auditinfo_addr_t AuditInfo = {};
		if (getaudit_addr(&AuditInfo, sizeof(AuditInfo)) != 0 || !(AuditInfo.ai_flags & AU_SESSION_FLAG_HAS_GRAPHIC_ACCESS))
			Features &= ~EDaemonFeature_LocalUserDaemon;

		return Features;
	}

	EActionResult CDaemon::f_Start()
	{
		return mp_pDetails->f_Start();
	}

	EActionResult CDaemon::f_Stop(bool _bWait)
	{
		return mp_pDetails->f_Stop(_bWait);
	}

	EActionResult CDaemon::f_Restart(bool _bWait)
	{
		return mp_pDetails->f_Restart(_bWait);
	}

	EActionResult CDaemon::f_Exists(bool &_bExists) const
	{
		return mp_pDetails->f_Exists(_bExists);
	}

	EActionResult CDaemon::f_Add(bool _bCheckForExisting)
	{
		return mp_pDetails->f_Add(_bCheckForExisting);
	}

	EActionResult CDaemon::f_Remove()
	{
		return mp_pDetails->f_Remove();
	}

	// Change the max shutdown time of the installed daemon to the one in the parameters and leave the daemon running.
	// launchd reads it when the daemon is loaded, so it applies after f_Restart or a reboot, but not when launchd starts a daemon that
	// exited on its own again.
	EActionResult CDaemon::f_Update()
	{
		return mp_pDetails->f_Update();
	}

	EActionResult CDaemon::f_Run()
	{
		return mp_pDetails->f_Run();
	}

	EActionResult CDaemon::f_RunAsProgram(bool _bDebug)
	{
		return mp_pDetails->f_RunAsProgram(_bDebug);
	}

	bool CDaemon::f_IsShutdown() const
	{
		return mp_pDetails->f_IsShutdown();
	}

	void CDaemon::f_ReportError(NStr::CStr const &_Error)
	{
		mp_pDetails->f_ReportError(_Error);
	}

	void CDaemon::f_ReportInformation(NStr::CStr const &_Heading, NStr::CStr const &_Information)
	{
		mp_pDetails->f_ReportInformation(_Heading, _Information);
	}

	EReportError CDaemon::f_ReportErrorYesNo(NStr::CStr const &_Error, EReportError _Default)
	{
		return mp_pDetails->f_ReportErrorYesNo(_Error, _Default);
	}

	void CDaemon::fs_QuitDaemon()
	{
		CDetails::fs_SigTermHandler(SIGTERM);
		fg_CancelRunDaemonStatusApp();
	}

	bool CDaemon::fs_SupportsAutoRestart()
	{
		return true;
	}
}
