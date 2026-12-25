// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Daemon/Daemon>
#include <signal.h>
#include "Malterlib_Daemon_PlatformImp_Linux_Systemd.h"
#include "Malterlib_Daemon_PlatformImp_Linux_OpenRC.h"
#include "Malterlib_Daemon_PlatformImp_Linux_Script.h"

#include <errno.h>

extern "C"
{
#include <unistd.h>
}

#include <Mib/Core/PlatformSpecific/PosixErrNo>
#include <Mib/Core/PlatformSpecific/PosixSignal>
#include <Mib/Process/ProcessLaunch>

namespace NMib::NDaemon
{
	struct CDaemon::CDetails
	{
		CDetails(CDaemon *_pOwner);
		~CDetails();

		static bool fs_SupportsAutoRestart();
		bool f_SupportsAutoRestart() const;
		bool f_PrepareUserAndGroup(CDaemonParams const &_Params);
		EActionResult f_Start();
		EActionResult f_Stop(bool _bWait);
		EActionResult f_Restart(bool _bWait);
		EActionResult f_Exists(bool &_bExists) const;
		EActionResult f_Add(bool _bCheckForExisting);
		EActionResult f_Remove();
		EActionResult f_Update();
		static void fs_SigHandler(int const _Signal);
		EActionResult f_Run();

	private:
		enum EDaemonInterrupt : uint32
		{
			EDaemonInterrupt_None     = 0
			, EDaemonInterrupt_Exit   = DMibBit(0)
			, EDaemonInterrupt_Pause  = DMibBit(1)
			, EDaemonInterrupt_Resume = DMibBit(2)
		};

		bool fp_CheckDaemonIntegration() const;
		EActionResult fp_RunDaemon();
		void fp_DaemonResume();
		void fp_DaemonPause();
		void fp_DaemonCreate();
		void fp_DaemonDestroy();

		static CDetails *msp_pThis;

		NStorage::TCUniquePointer<CDaemonSystemInterface> mp_pDaemonIntegration;

		NAtomic::TCAtomic<uint32> mp_InterruptedReason;
		NThread::CEventAutoReset mp_InterruptedEvent;
		CDaemon *mp_pOwner;
		NStorage::TCUniquePointer<CDaemonImp> mp_pImp;
	};

	CDaemon::CDetails::CDetails(CDaemon *_pOwner)
		: mp_pOwner(_pOwner)
		, mp_InterruptedReason(EDaemonInterrupt_None)
	{
		if (msp_pThis)
			DMibError("You cannot have two daemons running in the same process at once");
		else
			msp_pThis = this;

		if (CSystemd::fs_IsSupported())
		{
			DMibLog(DebugVerbose1, "Systemd supported.", 0);
			mp_pDaemonIntegration = fg_Construct<CSystemd>(_pOwner);
		}
		else if (COpenRC::fs_IsSupported())
		{
			DMibLog(DebugVerbose1, "OpenRC supported.", 0);
			mp_pDaemonIntegration = fg_Construct<COpenRC>(_pOwner);
		}
		else if (CScript::fs_IsSupported())
		{
			DMibLog(DebugVerbose1, "Script supported.", 0);
			mp_pDaemonIntegration = fg_Construct<CScript>(_pOwner);
		}
	}

	CDaemon::CDetails::~CDetails()
	{
		msp_pThis = nullptr;
	}

	bool CDaemon::CDetails::fs_SupportsAutoRestart()
	{
		if (!msp_pThis)
			return false;
		return msp_pThis->f_SupportsAutoRestart();
	}

	bool CDaemon::CDetails::f_SupportsAutoRestart() const
	{
		if (!mp_pDaemonIntegration)
			return false;
		return mp_pDaemonIntegration->f_SupportsAutoRestart();
	}

	bool CDaemon::CDetails::f_PrepareUserAndGroup(CDaemonParams const &_Params)
	{
		NStr::CStr StdOut, StdErr;
		int GID, UID;

		NStr::CStr GroupName = _Params.f_GetRunAsGroup();
		NStr::CStr UserName = _Params.f_GetRunAsUser();

		// Create group if not exists
		if (GroupName.f_IsEmpty())
			GroupName = "root";

		if (UserName.f_IsEmpty())
			UserName = "root";

		NStr::CStr ReturnGID;

		try
		{
			if (!NSys::fg_UserManagement_GroupExists(GroupName, ReturnGID))
				NSys::fg_UserManagement_CreateGroup(GroupName, ReturnGID);
		}
		catch (NMib::NException::CException &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Exception when creating group named {}\n{}") << GroupName << _Exception.f_GetErrorStr());
			if (NMib::NProcess::NPlatform::fg_Process_GetElevation() == NMib::NProcess::EProcessElevation_IsNotElevated)
				mp_pOwner->f_ReportError("Perhaps you need to use sudo?");
			return false;
		}

		GID = ReturnGID.f_ToInt(-1);

		if (GID == -1)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Group {} is invalid") << GroupName);
			return false;
		}

		// Create user if not exists

		NStr::CStr ReturnUID;

		try
		{
			if (!NSys::fg_UserManagement_UserExists(UserName, ReturnUID))
			{
				NSys::fg_UserManagement_CreateUser
					(
						GroupName
						, UserName
						, ""
						, _Params.f_GetDaemonDescription()
						, _Params.f_GetRootDirectory()
						, ReturnUID
						, NSys::EUserManagementCreateUserFlag_None
					)
				;
			}
		}
		catch (NMib::NException::CException &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Unable to create user named {}\n{}") << UserName << _Exception.f_GetErrorStr());
			if (NMib::NProcess::NPlatform::fg_Process_GetElevation() == NMib::NProcess::EProcessElevation_IsNotElevated)
				mp_pOwner->f_ReportError("Perhaps you need to use sudo?");
			return false;
		}

		UID = ReturnUID.f_ToInt(-1);

		if (UID == -1)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("User {} is invalid") << UserName);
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

	EActionResult CDaemon::CDetails::f_Start()
	{
		if (!fp_CheckDaemonIntegration())
			return EActionResult_Failure;

		return mp_pDaemonIntegration->f_Start(mp_pOwner->mp_Params);
	}

	EActionResult CDaemon::CDetails::f_Stop(bool _bWait)
	{
		if (!fp_CheckDaemonIntegration())
			return EActionResult_Failure;

		return mp_pDaemonIntegration->f_Stop(mp_pOwner->mp_Params, _bWait);
	}

	EActionResult CDaemon::CDetails::f_Restart(bool _bWait)
	{
		if (!fp_CheckDaemonIntegration())
			return EActionResult_Failure;

		return mp_pDaemonIntegration->f_Restart(mp_pOwner->mp_Params, _bWait);
	}

	EActionResult CDaemon::CDetails::f_Exists(bool &_bExists) const
	{
		_bExists = false;
		if (!fp_CheckDaemonIntegration())
			return EActionResult_Failure;

		return mp_pDaemonIntegration->f_Exists(mp_pOwner->mp_Params, _bExists);
	}

	EActionResult CDaemon::CDetails::f_Add(bool _bCheckForExisting)
	{
		if (!fp_CheckDaemonIntegration())
			return EActionResult_Failure;

		if ((!mp_pOwner->mp_Params.f_GetRunAsUser().f_IsEmpty() || !mp_pOwner->mp_Params.f_GetRunAsGroup().f_IsEmpty()) && !f_PrepareUserAndGroup(mp_pOwner->mp_Params))
			return EActionResult_Failure;

		return mp_pDaemonIntegration->f_Add(mp_pOwner->mp_Params, _bCheckForExisting);
	}

	EActionResult CDaemon::CDetails::f_Remove()
	{
		if (!fp_CheckDaemonIntegration())
			return EActionResult_Failure;

		return mp_pDaemonIntegration->f_Remove(mp_pOwner->mp_Params);
	}

	EActionResult CDaemon::CDetails::f_Update()
	{
		if (!fp_CheckDaemonIntegration())
			return EActionResult_Failure;

		return mp_pDaemonIntegration->f_Update(mp_pOwner->mp_Params);
	}

	void CDaemon::CDetails::fs_SigHandler(int const _Signal)
	{
		sigset_t WaitSet;
		sigset_t OldSet;
		sigemptyset(&WaitSet);
		sigaddset(&WaitSet, SIGTERM);
		sigaddset(&WaitSet, SIGINT);
		sigaddset(&WaitSet, SIGTSTP);
		sigaddset(&WaitSet, SIGCONT);
		pthread_sigmask(SIG_BLOCK, &WaitSet, &OldSet);

		auto Cleanup = g_OnScopeExit / [&]
			{
				pthread_sigmask(SIG_SETMASK, &OldSet, nullptr);
			}
		;

		switch (_Signal)
		{
		case SIGTSTP: msp_pThis->mp_InterruptedReason.f_FetchOr(EDaemonInterrupt_Pause); break;
		case SIGCONT: msp_pThis->mp_InterruptedReason.f_FetchOr(EDaemonInterrupt_Resume); break;
		default: msp_pThis->mp_InterruptedReason.f_FetchOr(EDaemonInterrupt_Exit); break;
		}
		msp_pThis->mp_InterruptedEvent.f_Signal();
	}

	EActionResult CDaemon::CDetails::f_Run()
	{
		if (!mp_pOwner->mp_Params.f_GetRunAsUser().f_IsEmpty() || !mp_pOwner->mp_Params.f_GetRunAsGroup().f_IsEmpty())
		{
			NMib::NProcess::CProcessLaunchParams Params;
			Params.m_Target = mp_pOwner->mp_Params.f_GetExecutablePath();
			Params.m_Parameters = NStr::CStr::CFormat("-Service {}") << mp_pOwner->mp_Params.f_GetDaemonName();

			if (!mp_pOwner->mp_Params.f_GetRunAsUser().f_IsEmpty())
			{
				// Service managers give a daemon the groups of its user
				Params.m_RunAsUser = mp_pOwner->mp_Params.f_GetRunAsUser();
				Params.m_bIncludeUserGroups = true;
			}
			else
				Params.m_bMakeEffectiveUserReal = true;

			if (!mp_pOwner->mp_Params.f_GetRunAsGroup().f_IsEmpty())
				Params.m_RunAsGroup = mp_pOwner->mp_Params.f_GetRunAsGroup();
			else if (mp_pOwner->mp_Params.f_GetRunAsUser().f_IsEmpty())
				Params.m_bMakeEffectiveGroupReal = true;

			Params.m_bShowLaunched = false;
			Params.m_bEnableStdRedirection = true;
			Params.m_bSeparateStdErr = true;

			uint32 ExitCode = 1;
			bool bExit = false;

			Params.m_fOnStateChange = [&](NMib::NProcess::CProcessLaunchStateChangeVariant const &_State, fp64 _TimeSinceStart)
				{
					switch (_State.f_GetTypeID())
					{
					case NMib::NProcess::EProcessLaunchState_Exited:
						{
							NMib::fg_Volatile(ExitCode) = _State.f_Get<NMib::NProcess::EProcessLaunchState_Exited>();
							bExit = true;
							mp_InterruptedEvent.f_Signal();
						}
						break;
					case NMib::NProcess::EProcessLaunchState_LaunchFailed:
						{
							DMibConErrOut("Launch failed: {}{\n}", _State.f_Get<NMib::NProcess::EProcessLaunchState_LaunchFailed>());
							bExit = true;
							mp_InterruptedEvent.f_Signal();
						}
						break;
					case NMib::NProcess::EProcessLaunchState_Launched:
						{
						}
						break;
					}
				}
			;

			Params.m_fOnOutput = [&](NMib::NProcess::EProcessLaunchOutputType _OutputType, NMib::NStr::CStr const &_Output)
				{
					if (_OutputType == NMib::NProcess::EProcessLaunchOutputType_StdOut)
						DMibConOutRaw(_Output);
					else
						DMibConErrOutRaw(_Output);
				}
			;

			NMib::NProcess::CProcessLaunch Launcher(Params, NMib::NProcess::EProcessLaunchCloseFlag_BlockOnExit);

			NPlatform::fg_SetSignalHandler(SIGTERM, fs_SigHandler);
			NPlatform::fg_SetSignalHandler(SIGINT, fs_SigHandler);
			NPlatform::fg_SetSignalHandler(SIGTSTP, fs_SigHandler);
			NPlatform::fg_SetSignalHandler(SIGCONT, fs_SigHandler);

			while (!bExit)
			{
				auto Interrupts = mp_InterruptedReason.f_Exchange(EDaemonInterrupt_None);
				if (Interrupts & EDaemonInterrupt_Pause)
					Launcher.f_Signal(SIGTSTP);
				if (Interrupts & EDaemonInterrupt_Resume)
					Launcher.f_Signal(SIGCONT);
				if (Interrupts & EDaemonInterrupt_Exit)
					Launcher.f_Signal(SIGTERM);
				if (!bExit)
					mp_InterruptedEvent.f_Wait();
			}

			return (EActionResult)ExitCode;
		}

		return fp_RunDaemon();
	}

	bool CDaemon::CDetails::fp_CheckDaemonIntegration() const
	{
		if (mp_pDaemonIntegration)
			return true;

		mp_pOwner->f_ReportError("No supported daemon system detected.");
		return false;
	}

	EActionResult CDaemon::CDetails::fp_RunDaemon()
	{
		auto fSigterm = NPlatform::fg_SetSignalHandler(SIGTERM, fs_SigHandler);
		auto fSigint = NPlatform::fg_SetSignalHandler(SIGINT, fs_SigHandler);
		auto fSigstp = NPlatform::fg_SetSignalHandler(SIGTSTP, fs_SigHandler);
		auto fSigcont = NPlatform::fg_SetSignalHandler(SIGCONT, fs_SigHandler);

		auto Cleanup = g_OnScopeExit / [&]
			{
				NPlatform::fg_SetSignalHandler(SIGTERM, fSigterm);
				NPlatform::fg_SetSignalHandler(SIGINT, fSigint);
				NPlatform::fg_SetSignalHandler(SIGTSTP, fSigstp);
				NPlatform::fg_SetSignalHandler(SIGCONT, fSigcont);
			}
		;

		fp_DaemonCreate();

		if (!mp_pImp->f_DaemonValidate(mp_pOwner))
			return EActionResult_Failure;

		auto const &Params = mp_pOwner->f_GetDaemonParams();
		auto const &fWaitOnce = Params.f_GetMainThreadWaitOnce();
		auto const &fWake = Params.f_GetMainThreadWake();

		// The signal handlers only signal the event, so this thread turns an interrupt into a wake of the main thread loop. A wake
		// can arrive between the check of the interrupts and fWaitOnce, so fWake must stay pending until the next wait, as a
		// wake of a GLib main context does
		NAtomic::TCAtomic<bool> bStopWaker = false;
		NStorage::TCUniquePointer<NThread::CThreadObject, NMemory::CDefaultAllocator> pWaker;
		if (fWaitOnce)
		{
			pWaker = NThread::CThreadObject::fs_StartThread
				(
					[&](NThread::CThreadObject *_pThread) -> aint
					{
						while (!bStopWaker.f_Load())
						{
							mp_InterruptedEvent.f_Wait();
							fWake();
						}

						return 0;
					}
					, "Daemon interrupts"
				)
			;
		}

		auto fStopWaker = [&]
			{
				if (!pWaker)
					return;

				bStopWaker = true;
				mp_InterruptedEvent.f_Signal();
				pWaker->f_Stop(true);
				pWaker = nullptr;
			}
		;
		auto StopWaker = g_OnScopeExit / [&]
			{
				fStopWaker();
			}
		;

		bool bExit = false;
		while (!bExit)
		{
			auto Interrupts = mp_InterruptedReason.f_Exchange(EDaemonInterrupt_None);
			if (Interrupts & EDaemonInterrupt_Exit)
			{
				bExit = true;
				break;
			}

			if (Interrupts & EDaemonInterrupt_Pause)
				fp_DaemonPause();

			if (Interrupts & EDaemonInterrupt_Resume)
				fp_DaemonResume();

			if (fWaitOnce)
			{
				if (!Interrupts)
					fWaitOnce();
			}
			else
				mp_InterruptedEvent.f_Wait();
		}

		// The waker calls fWake once more when it stops, which can use what the daemon destroys
		fStopWaker();
		fp_DaemonDestroy();

		return EActionResult_Success;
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

	CDaemon::CDetails *CDaemon::CDetails::msp_pThis = nullptr;

	CDaemon::CDaemon(CDaemonParams const &_Params)
		: mp_pDetails(fg_Construct(this))
		, mp_Params(_Params)
	{
	}

	CDaemon::~CDaemon()
	{
	}

	namespace
	{
		struct CCalcFeatures
		{
			CCalcFeatures();

			EDaemonFeature m_SupportedFeatures;
		};

		CCalcFeatures::CCalcFeatures()
		{
			m_SupportedFeatures = EDaemonFeature_GlobalDaemon;
			try
			{
				if (NMib::NFile::CFile::fs_FileExists(NStr::CStr("/etc/redhat-release")))
				{
					NStr::CStr Contents = NMib::NFile::CFile::fs_ReadStringFromFile(NStr::CStr("/etc/redhat-release"));

					if (Contents.f_StartsWith("Fedora release 18 ") || Contents.f_StartsWith("Fedora release 19 "))
						m_SupportedFeatures |= EDaemonFeature_EscapedPathBroken;
				}
			}
			catch (NMib::NException::CException const &)
			{
			}

			try
			{
				if (NMib::NFile::CFile::fs_FileExists(NStr::CStr("/etc/SuSE-release")))
				{
					NStr::CStr Contents = NMib::NFile::CFile::fs_ReadStringFromFile(NStr::CStr("/etc/SuSE-release"));

					if (Contents.f_StartsWith("openSUSE"))
						m_SupportedFeatures |= EDaemonFeature_EscapedPathBroken;
				}
			}
			catch (NMib::NException::CException const &)
			{
			}

			if (CSystemd::fs_IsSupported())
				m_SupportedFeatures |= EDaemonFeature_LocalUserDaemon | EDaemonFeature_AllUsersDaemon;
			else if (COpenRC::fs_IsSupported())
			{
			}
			else if (CScript::fs_IsSupported())
			{
			}
			else
			{
				// No supported daemon system detected (e.g. inside containers)
				m_SupportedFeatures &= ~EDaemonFeature_GlobalDaemon;
			}
		}

		constinit NStorage::TCAggregate<CCalcFeatures> g_SupportedFeatures = {DAggregateInit};
	}

	EDaemonFeature CDaemon::fs_SupportedFeatures()
	{
		return (*g_SupportedFeatures).m_SupportedFeatures;
	}

	EDaemonFeature CDaemon::fs_SessionSupportedFeatures()
	{
		return fs_SupportedFeatures();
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
	// systemd uses it at once, or for a daemon for all users when it is restarted or the user logs in again. The init scripts use it at the next stop.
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
		return mp_pDetails->f_Run();
	}

	bool CDaemon::f_IsShutdown() const
	{
		return false;
	}

	void CDaemon::f_ReportInformation(NStr::CStr const &_Heading, NStr::CStr const &_Message)
	{
		f_GetDaemonParams().f_ReportInformation(_Heading, _Message);
	}

	void CDaemon::f_ReportError(NStr::CStr const &_Message)
	{
		f_GetDaemonParams().f_ReportError(_Message);
	}

	EReportError CDaemon::f_ReportErrorYesNo(NStr::CStr const &_Message, EReportError _Default)
	{
		return f_GetDaemonParams().f_ReportErrorYesNo(_Message, _Default);
	}

	bool CDaemon::fs_SupportsAutoRestart()
	{
		return CDaemon::CDetails::fs_SupportsAutoRestart();
	}

	void CDaemon::fs_QuitDaemon()
	{
		CDetails::fs_SigHandler(SIGTERM);
	}
}
