// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Daemon_PlatformImp_Linux_OpenRC.h"
#include <Mib/Process/ProcessLaunch>

#define DInitD "/etc/init.d"
#define DOpenRCRunBin "/sbin/openrc-run"
#define DSoftLevelFile "/run/openrc/softlevel"
#define DStartedDirectory "/run/openrc/started"

namespace NMib::NDaemon
{
	static NStr::CStr fsg_GetScriptFilename(CDaemonParams const &_Params)
	{
		return _Params.f_GetDaemonName();
	}

	// Empty when it is not installed
	static NStr::CStr fsg_GetRCUpdatePath()
	{
		// Debian moved it after version 13
		for (NStr::CStr Path : {"/sbin/rc-update", "/usr/bin/rc-update"})
		{
			if (NFile::CFile::fs_FileExists(Path))
				return Path;
		}

		return {};
	}

	NStr::CStr COpenRC::fp_GetScriptDirectory(EDaemonMode _Mode) const
	{
		return mp_ScriptDirectory;
	}

	NStr::CStr COpenRC::fp_GetScriptPath(CDaemonParams const &_Params) const
	{
		NStr::CStr ScriptFileDirectory = fp_GetScriptDirectory(_Params.f_GetDaemonMode());
		return NStr::CStr::CFormat("{}/{}") << ScriptFileDirectory << fsg_GetScriptFilename(_Params);
	}

	bool COpenRC::fs_IsSupported()
	{
		// OpenRC can be installed without having booted the system. Only booting with it writes the runlevel
		return NFile::CFile::fs_FileExists(NStr::CStr(DInitD))
			&& NFile::CFile::fs_FileExists(NStr::CStr(DSoftLevelFile))
			&& !fsg_GetRCUpdatePath().f_IsEmpty()
			&& NFile::CFile::fs_FileExists(NStr::CStr(DOpenRCRunBin))
		;
	}

	COpenRC::COpenRC(CDaemon *_pOwner)
		: CDaemonSystemInterfaceLauncher(_pOwner)
	{
		if (NFile::CFile::fs_FileExists(NStr::CStr(DInitD)))
			mp_ScriptDirectory = DInitD;

		DMibLog(DebugVerbose1, "Script directory: {}", mp_ScriptDirectory);
	}

	bool COpenRC::fp_IsRunning(NStr::CStr const &_ScriptFilePath)
	{
		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		return NMib::NProcess::CProcessLaunch::fs_LaunchBlock(_ScriptFilePath, "status", Result, Error, ExitCode) && !ExitCode;
	}

	bool COpenRC::fp_GetStatusAdded(NStr::CStr const &_DaemonName)
	{
		NStr::CStr ListResult;

		NStr::CStr ListError;
		uint32 ExitCode = 0;

		NMib::NProcess::CProcessLaunch::fs_LaunchBlock(fsg_GetRCUpdatePath(), "show default", ListResult, ListError, ExitCode);

		if (ExitCode)
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Error listing services: {}") << ListError);

		for (auto &Line : ListResult.f_SplitLine<true>())
		{
			// The runlevel is empty for a service that isn't in it, which verbose listings include
			NStr::CStr Runlevel = Line;
			if (fg_GetStrSep(Runlevel, "|").f_Trim() == _DaemonName)
				return !Runlevel.f_Trim().f_IsEmpty();
		}

		return false;
	}

	EActionResult COpenRC::fp_AddToRunlevel(NStr::CStr const &_DaemonName)
	{
		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		if
		(
			!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(fsg_GetRCUpdatePath(), NStr::CStr::CFormat("add {} default") << _DaemonName, Result, Error, ExitCode)
			|| ExitCode
			|| !Error.f_IsEmpty()
		)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to add daemon {} to runlevel default: {}") << _DaemonName << Error);
			return EActionResult_Failure;
		}

		return EActionResult_Success;
	}

	EActionResult COpenRC::f_Start(CDaemonParams const &_Params)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);
		try
		{
			if (!NFile::CFile::fs_FileExists(ScriptFilePath, NFile::EFileAttrib_File))
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Daemon file does not exist: {}") << ScriptFilePath);
				return EActionResult_Failure;
			}
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to check for existing daemon file: {}") << _Exception.f_GetErrorStr());
			return EActionResult_Failure;
		}

		// Without OpenRC counting the daemon as started, it would not stop the daemon at shutdown. Starting it again corrects that
		if (fp_IsRunning(ScriptFilePath) && NFile::CFile::fs_FileExists(NStr::CStr(NStr::CStr::CFormat("{}/{}") << DStartedDirectory << fsg_GetScriptFilename(_Params))))
		{
			mp_pOwner->f_ReportInformation("Start daemon", NStr::CStr::CFormat("Daemon was already running: {}") << ScriptFilePath);
			return EActionResult_Success;
		}

		// OpenRC counts a crashed daemon as started and doesn't start it until its state is reset. This fails when OpenRC doesn't count it as
		// started, and for the init script that CScript installed on this system before it was recognized as an OpenRC system
		if (NMib::NProcess::CProcessLaunch::fs_LaunchBlock(ScriptFilePath, "--ifstarted zap", Result, Error, ExitCode) && !ExitCode)
			mp_pOwner->f_ReportInformation("Start daemon", NStr::CStr::CFormat("Reset the state of the crashed daemon {}") << ScriptFilePath);

		if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(ScriptFilePath, "start", Result, Error, ExitCode) || ExitCode)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Error starting daemon {}\nReturned with code {}: {}") << ScriptFilePath << ExitCode << Error);
			return EActionResult_Failure;
		}

		// OpenRC also reports success when it still counts a crashed daemon as started, because resetting its state requires root
		if (!fp_IsRunning(ScriptFilePath))
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Daemon {} was not started. Perhaps you need to use sudo?") << ScriptFilePath);
			return EActionResult_Failure;
		}

		mp_pOwner->f_ReportInformation("Start daemon", NStr::CStr::CFormat("Daemon {} was successfully started") << ScriptFilePath);
		return EActionResult_Success;
	}

	EActionResult COpenRC::f_Stop(CDaemonParams const &_Params, bool _bWait)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		if (_Params.f_GetKeepRunning())
			return EActionResult_Success;

		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);

		bool bSerivceExists;
		if (f_Exists(_Params, bSerivceExists) == EActionResult_Failure)
			return EActionResult_Failure;
		if (!bSerivceExists)
		{
			mp_pOwner->f_ReportInformation("Stop Daemon", NStr::CStr::CFormat("Daemon is not installed at '{}' so it was not stopped") << ScriptFilePath);
			return EActionResult_Success;
		}

		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(ScriptFilePath, "stop", Result, Error, ExitCode) || ExitCode)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Error stopping daemon {}\nReturned with code {}: {}") << ScriptFilePath << ExitCode << Error);
			return EActionResult_Failure;
		}

		// OpenRC reports success without stopping a daemon that it doesn't count as started, as after its state was reset by hand
		if (fp_IsRunning(ScriptFilePath))
		{
			NStr::CStr Parameters = NProcess::CProcessLaunchParams::fs_GetParams({fsp_GetLauncherPath(_Params), "stop"});
			if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock("/bin/sh", Parameters, Result, Error, ExitCode) || ExitCode)
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Error stopping daemon {}\nReturned with code {}: {}") << ScriptFilePath << ExitCode << Error);
				return EActionResult_Failure;
			}
		}

		mp_pOwner->f_ReportInformation("Stop daemon", NStr::CStr::CFormat("Daemon {} was successfully stopped") << ScriptFilePath);
		return EActionResult_Success;
	}

	EActionResult COpenRC::f_Restart(CDaemonParams const &_Params, bool _bWait)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		if (_Params.f_GetKeepRunning())
			return EActionResult_Success;

		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);

		bool bSerivceExists;
		if (f_Exists(_Params, bSerivceExists) == EActionResult_Failure)
			return EActionResult_Failure;
		if (!bSerivceExists)
		{
			mp_pOwner->f_ReportInformation("Restart daemon", NStr::CStr::CFormat("Daemon is not installed at '{}' so it was not restarted") << ScriptFilePath);
			return EActionResult_Success;
		}

		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(ScriptFilePath, "restart", Result, Error, ExitCode) || ExitCode)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Error restarting daemon {}\nReturned with code {}: {}") << ScriptFilePath << ExitCode << Error);
			return EActionResult_Failure;
		}

		mp_pOwner->f_ReportInformation("Restart daemon", NStr::CStr::CFormat("Daemon {} was successfully restarted") << ScriptFilePath);
		return EActionResult_Success;
	}

	NStr::CStr COpenRC::fp_CreateScriptFromParams(CDaemonParams const &_Params) const
	{
		NStr::CStr Script;

		Script += "#!" DOpenRCRunBin "\n\n";

		Script += "# Author: " DMibStringize(DProductContact) "\n\n";

		Script += NStr::CStr::CFormat("description={}\n") << NMib::NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetDaemonDescription());
		Script += NStr::CStr::CFormat("NAME={}\n") << NMib::NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetDaemonName());
		Script += NStr::CStr::CFormat("LAUNCHER={}\n") << NMib::NStr::fg_StrEscapeBashSingleQuotes(fsp_GetLauncherPath(_Params));

		// OpenRC refuses to start a service that needs a missing one, and not every distribution has these. At shutdown it only waits a minute
		// for the services that want localmount before it unmounts, unless they have no timeout
		Script += R"-----(
depend()
{
	want localmount
	use net
	after bootmisc netmount
	keyword -timeout
}

start()
{
	ebegin "Starting $NAME"
	# A daemon that still runs although OpenRC counts it as stopped would keep running through a restart
	/bin/sh "$LAUNCHER" stop > /dev/null && /bin/sh "$LAUNCHER" start
	eend $?
}

stop()
{
	ebegin "Stopping $NAME"
	/bin/sh "$LAUNCHER" stop
	eend $?
}

status()
{
	/bin/sh "$LAUNCHER" status
}
)-----";

		return Script;
	}

	EActionResult COpenRC::f_Add(CDaemonParams const &_Params, bool _bCheckForExisting)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		NStr::CStr ScriptFileDirectory = fp_GetScriptDirectory(_Params.f_GetDaemonMode());
		NStr::CStr ScriptFilePath = NStr::CStr::CFormat("{}/{}") << ScriptFileDirectory << fsg_GetScriptFilename(_Params);
		NStr::CStr DaemonName = fsg_GetScriptFilename(_Params);

		if (ScriptFileDirectory.f_IsEmpty())
		{
			mp_pOwner->f_ReportError("Failed to locate script directory");
			return EActionResult_Failure;
		}

		if (_bCheckForExisting)
		{
			if (NFile::CFile::fs_FileExists(ScriptFilePath, NFile::EFileAttrib_File))
			{
				if (!fp_IsLauncherThisExecutable(_Params))
					return EActionResult_Failure;

				return fp_GetStatusAdded(DaemonName) ? EActionResult_Success : fp_AddToRunlevel(DaemonName);
			}
		}

		{
			bool bAlreadyExists = false;
			EActionResult Result = f_Exists(_Params, bAlreadyExists);
			if (Result != EActionResult_Success)
				return Result;

			if (bAlreadyExists)
			{
				mp_pOwner->f_ReportError("Daemon already exists, remove it manually with --daemon-remove before trying to add again.");
				return EActionResult_Failure;
			}
		}

		NStr::CStr Data = fp_CreateScriptFromParams(_Params);

		try
		{
			NStr::CStr Error;
			if (!_Params.f_GetDisableWriteDaemon() && !_Params.f_WriteDaemonModeFile(Error))
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to write daemon mode file: {}") << Error);

			if (!NFile::CFile::fs_FileExists(ScriptFileDirectory, NFile::EFileAttrib_Directory))
				NFile::CFile::fs_CreateDirectory(ScriptFileDirectory);

			fp_WriteLauncher(_Params);
			NFile::CFile::fs_WriteStringToFile(NStr::CStr(ScriptFilePath), Data, false);

			NFile::EFileAttrib Attribs = NFile::CFile::fs_GetAttributes(ScriptFilePath);
			Attribs |= NFile::EFileAttrib_Executable;
			NFile::CFile::fs_SetAttributes(ScriptFilePath, Attribs);
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to install daemon at {}: {}") << ScriptFilePath << _Exception.f_GetErrorStr());
			return EActionResult_Failure;
		}

		if (fp_AddToRunlevel(DaemonName) == EActionResult_Failure)
			return EActionResult_Failure;

		mp_pOwner->f_ReportInformation("Add Daemon", NStr::CStr::CFormat("Successfully installed daemon at {}") << ScriptFilePath);
		return EActionResult_Success;
	}

	EActionResult COpenRC::f_Remove(CDaemonParams const &_Params)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		if (f_Stop(_Params, false) == EActionResult_Failure)
			return EActionResult_Failure;

		NStr::CStr DaemonName = fsg_GetScriptFilename(_Params);
		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);

		// Remove daemon from runlevel
		if (fp_GetStatusAdded(DaemonName))
		{
			NStr::CStr Result;
			NStr::CStr Error;
			uint32 ExitCode = 0;

			if
			(
				!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(fsg_GetRCUpdatePath(), NStr::CStr::CFormat("del {} default") << DaemonName, Result, Error, ExitCode)
				|| ExitCode
				|| !Error.f_IsEmpty()
			)
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to remove daemon {} from runlevel default: {}") << DaemonName << Error);
				return EActionResult_Failure;
			}

			mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Successfully removed daemon {} from runlevel default") << DaemonName);
		}
		else
			mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Daemon {} did not exist in runlevel default") << DaemonName);

		bool bSerivceExists;
		if (f_Exists(_Params, bSerivceExists) == EActionResult_Failure)
			return EActionResult_Failure;
		if (!bSerivceExists)
		{
			mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Daemon is not installed at '{}' so it was not removed") << ScriptFilePath);
			return EActionResult_Success;
		}

		try
		{
			NFile::CFile::fs_DeleteFile(ScriptFilePath);
			fp_DeleteLauncher(_Params);
			NStr::CStr Error;
			if (!_Params.f_RemoveDaemonModeFile(Error))
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to remove daemon mode file: {}") << Error);
		}
		catch (NFile::CExceptionFile &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to remove daemon at {}: {}\nPerhaps you need to use sudo?") << ScriptFilePath << _Exception.f_GetErrorStr());
			return EActionResult_Failure;
		}

		mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Successfully removed daemon from {}") << ScriptFilePath);
		return EActionResult_Success;
	}

	bool COpenRC::f_SupportsAutoRestart() const
	{
		return false;
	}

	EActionResult COpenRC::f_Update(CDaemonParams const &_Params)
	{
		return fp_UpdateLauncher(_Params);
	}

	EActionResult COpenRC::f_Exists(CDaemonParams const &_Params, bool &_bExists) const
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		_bExists = false;
		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);
		try
		{
			if (NFile::CFile::fs_FileExists(ScriptFilePath, NFile::EFileAttrib_File))
				_bExists = true;
			return EActionResult_Success;
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to check for existing file {}: {}") << ScriptFilePath << _Exception.f_GetErrorStr());
		}

		return EActionResult_Failure;
	}
}
