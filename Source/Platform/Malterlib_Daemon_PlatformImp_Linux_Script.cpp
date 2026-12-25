// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Daemon_PlatformImp_Linux_Script.h"
#include <Mib/Process/ProcessLaunch>

#define DInitD "/etc/init.d"
#define DRcD "/etc/rc.d"
#define DChkConfig "/sbin/chkconfig"
#define DUpdateRcD "/usr/sbin/update-rc.d"
#define DInitRunLevels 345
#define DInitStartPrio 60
#define DInitStopPrio 20

namespace NMib::NDaemon
{
	static constexpr ch8 const *gc_pInitScript = R"-----(
# Load the VERBOSE setting and other rcS variables
[ -x "/lib/init/vars.sh" ] && . /lib/init/vars.sh

# Define LSB log_* functions.
if [ -x "/lib/lsb/init-functions" ]; then
	. /lib/lsb/init-functions
else
	log_success_msg()
	{
		echo "$@"
	}
	log_failure_msg()
	{
		echo "$@"
	}
fi

run()
{
	/bin/sh "$LAUNCHER" "$1"
	ExitCode=$?

	if [ $ExitCode = 0 ]; then
		[ "$VERBOSE" = no ] || log_success_msg "$DESC $2"
	else
		[ "$VERBOSE" = no ] || log_failure_msg "$DESC failed to $1"
		exit $ExitCode
	fi
}

case "$1" in
	start)
		run start started
		;;
	stop)
		run stop stopped
		;;
	restart|force-reload)
		run stop stopped
		run start started
		;;
	status)
		/bin/sh "$LAUNCHER" status
		;;
	*)
		echo "Usage: $SCRIPTNAME {start|stop|status|restart|force-reload}" >&2
		exit 3
		;;
esac
)-----";

	static NStr::CStr fsg_GetScriptFilename(CDaemonParams const &_Params)
	{
		return _Params.f_GetDaemonName();
	}

	NStr::CStr CScript::fp_GetScriptDirectory(EDaemonMode _Mode) const
	{
		return mp_ScriptDirectory;
	}

	NStr::CStr CScript::fp_GetScriptPath(CDaemonParams const &_Params) const
	{
		NStr::CStr ScriptFileDirectory = fp_GetScriptDirectory(_Params.f_GetDaemonMode());
		return NStr::CStr::CFormat("{}/{}") << ScriptFileDirectory << fsg_GetScriptFilename(_Params);
	}

	bool CScript::fs_IsSupported()
	{
		return (NFile::CFile::fs_FileExists(NStr::CStr(DInitD)) || NFile::CFile::fs_FileExists(NStr::CStr(DRcD)));
	}

	CScript::CScript(CDaemon *_pOwner)
		: CDaemonSystemInterfaceLauncher(_pOwner)
		, mp_ScriptRegistrationMethod(EScriptRegistrationMethod_None)
	{
		try
		{
			if (NFile::CFile::fs_FileExists(NStr::CStr(DInitD)))
				mp_ScriptDirectory = DInitD;
			else if (NFile::CFile::fs_FileExists(NStr::CStr(DRcD)))
				mp_ScriptDirectory = DRcD;

			if (NFile::CFile::fs_FileExists(NStr::CStr(DChkConfig)))
				mp_ScriptRegistrationMethod = EScriptRegistrationMethod_ChkConfig;
			else if (NFile::CFile::fs_FileExists(NStr::CStr(DUpdateRcD)))
				mp_ScriptRegistrationMethod = EScriptRegistrationMethod_UpdateRcD;
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Unable to check for script support: {}") << _Exception.f_GetErrorStr());
		}

		DMibLog(DebugVerbose1, "Script directory: {}", mp_ScriptDirectory);

		switch (mp_ScriptRegistrationMethod)
		{
		case EScriptRegistrationMethod_ChkConfig: DMibLog(DebugVerbose1, "Using {} for script management.", NStr::CStr(DChkConfig)); break;
		case EScriptRegistrationMethod_UpdateRcD: DMibLog(DebugVerbose1, "Using {} for script management.", NStr::CStr(DUpdateRcD)); break;
		default: DMibLog(DebugVerbose1, "No script management tool found.", 0); break;
		}
	}

	CScript::~CScript()
	{
	}

	EActionResult CScript::f_Start(CDaemonParams const &_Params)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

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

		{
			NStr::CStr Result;
			NStr::CStr Error;
			uint32 ExitCode = 0;

			if (NMib::NProcess::CProcessLaunch::fs_LaunchBlock(ScriptFilePath, "status", Result, Error, ExitCode) && !ExitCode)
			{
				mp_pOwner->f_ReportInformation("Start daemon", "Daemon already running");
				return EActionResult_Success;
			}
		}

		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(ScriptFilePath, "start", Result, Error, ExitCode) || ExitCode)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Error starting daemon {}\nReturned with code {}: {}") << ScriptFilePath << ExitCode << Error);
			return EActionResult_Failure;
		}
		return EActionResult_Success;
	}

	EActionResult CScript::f_Stop(CDaemonParams const &_Params, bool _bWait)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		if (_Params.f_GetKeepRunning())
			return EActionResult_Success;

		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);

		bool bDaemonExists = false;
		if (f_Exists(_Params, bDaemonExists) == EActionResult_Failure)
			return EActionResult_Failure;

		if (!bDaemonExists)
		{
			mp_pOwner->f_ReportInformation("Stop Daemon", NStr::CStr::CFormat("Daemon is not installed at '{}' so it has not been stopped") << ScriptFilePath);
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

		return EActionResult_Success;
	}

	EActionResult CScript::f_Restart(CDaemonParams const &_Params, bool _bWait)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		if (_Params.f_GetKeepRunning())
			return EActionResult_Success;

		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);

		bool bDaemonExists = false;
		if (f_Exists(_Params, bDaemonExists) == EActionResult_Failure)
			return EActionResult_Failure;

		if (!bDaemonExists)
		{
			mp_pOwner->f_ReportInformation("Restart Daemon", NStr::CStr::CFormat("Daemon is not installed at '{}' so it has not been restarted") << ScriptFilePath);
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

		return EActionResult_Success;
	}

	NStr::CStr CScript::fp_CreateScriptFromParams(CDaemonParams const &_Params) const
	{
		NStr::CStr Script;

		Script += "#!/bin/sh\n#\n";

		// Debian takes the runlevels from this header, and starts the daemon in none of them without it
		Script += "### BEGIN INIT INFO\n";
		Script += NStr::CStr::CFormat("# Provides:          {}\n") << _Params.f_GetDaemonName();
		Script += "# Required-Start:    $remote_fs $network\n"
			"# Required-Stop:     $remote_fs $network\n"
			"# Default-Start:     2 3 4 5\n"
			"# Default-Stop:      0 1 6\n"
		;
		Script += NStr::CStr::CFormat("# Short-Description: {}\n") << _Params.f_GetDaemonDisplayName();
		Script += "### END INIT INFO\n#\n";

		Script += "# chkconfig: " DMibStringize(DInitRunLevels) " " DMibStringize(DInitStartPrio) " " DMibStringize(DInitStopPrio) "\n";
		Script += NStr::CStr::CFormat("# description: {}\n") << _Params.f_GetDaemonDescription();

		Script += "# Author: " DMibStringize(DProductContact) "\n\n";

		Script += "PATH=/sbin:/usr/sbin:/bin:/usr/bin\n";
		Script += NStr::CStr::CFormat("DESC={}\n") << NMib::NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetDaemonDisplayName());
		Script += NStr::CStr::CFormat("SCRIPTNAME={}\n") << NMib::NStr::fg_StrEscapeBashSingleQuotes(fp_GetScriptPath(_Params));
		Script += NStr::CStr::CFormat("LAUNCHER={}\n") << NMib::NStr::fg_StrEscapeBashSingleQuotes(fsp_GetLauncherPath(_Params));
		Script += gc_pInitScript;

		return Script;
	}

	EActionResult CScript::fp_AddToRunlevels(CDaemonParams const &_Params) const
	{
		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		if (mp_ScriptRegistrationMethod == EScriptRegistrationMethod_ChkConfig)
		{
			if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(DChkConfig, NStr::CStr::CFormat("--add {}") << fsg_GetScriptFilename(_Params), Result, Error, ExitCode) || ExitCode)
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to add {} to runlevels {}: {}") << fsg_GetScriptFilename(_Params) << DInitRunLevels << Error);
				return EActionResult_Failure;
			}
			else
				mp_pOwner->f_ReportInformation("Add Daemon", NStr::CStr::CFormat("Successfully added {} to runlevels {}") << fsg_GetScriptFilename(_Params) << DInitRunLevels);
		}
		else if (mp_ScriptRegistrationMethod == EScriptRegistrationMethod_UpdateRcD)
		{
			if
			(
				!NMib::NProcess::CProcessLaunch::fs_LaunchBlock
				(
					DUpdateRcD
					, NStr::CStr::CFormat("{} defaults {}") << fsg_GetScriptFilename(_Params) << DInitStartPrio
					, Result
					, Error
					, ExitCode
				)
				|| ExitCode
			)
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to add {} to default runlevels: {}") << fsg_GetScriptFilename(_Params) << Error);
				return EActionResult_Failure;
			}
			else
				mp_pOwner->f_ReportInformation("Add Daemon", NStr::CStr::CFormat("Successfully added {} to default runlevels") << fsg_GetScriptFilename(_Params));
		}

		return EActionResult_Success;
	}

	EActionResult CScript::fp_RemoveFromRunlevels(CDaemonParams const &_Params) const
	{
		NStr::CStr Result;
		NStr::CStr Error;
		uint32 ExitCode = 0;

		if (mp_ScriptRegistrationMethod == EScriptRegistrationMethod_ChkConfig)
		{
			if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(DChkConfig, NStr::CStr::CFormat("--del {}") << fsg_GetScriptFilename(_Params), Result, Error, ExitCode) || ExitCode)
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to remove {} from runlevels {}: {}") << fsg_GetScriptFilename(_Params) << DInitRunLevels << Error);
				return EActionResult_Failure;
			}
			else
				mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Successfully removed {} from runlevels {}") << fsg_GetScriptFilename(_Params) << DInitRunLevels);
		}
		else if (mp_ScriptRegistrationMethod == EScriptRegistrationMethod_UpdateRcD)
		{
			if (!NMib::NProcess::CProcessLaunch::fs_LaunchBlock(DUpdateRcD, NStr::CStr::CFormat("-f {} remove") << fsg_GetScriptFilename(_Params), Result, Error, ExitCode) || ExitCode)
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to remove {} from default runlevels: {}") << fsg_GetScriptFilename(_Params) << Error);
				return EActionResult_Failure;
			}
			else
				mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Successfully removed {} from default runlevels") << fsg_GetScriptFilename(_Params));
		}

		return EActionResult_Success;
	}

	EActionResult CScript::f_Add(CDaemonParams const &_Params, bool _bCheckForExisting)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		NStr::CStr ScriptFileDirectory = fp_GetScriptDirectory(_Params.f_GetDaemonMode());
		NStr::CStr ScriptFilePath = NStr::CStr::CFormat("{}/{}") << ScriptFileDirectory << fsg_GetScriptFilename(_Params);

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

				return fp_AddToRunlevels(_Params);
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
			mp_pOwner->f_ReportInformation("Add Daemon", NStr::CStr::CFormat("Successfully installed daemon at {}") << ScriptFilePath);
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to install daemon at {}: {}") << ScriptFilePath << _Exception.f_GetErrorStr());
			return EActionResult_Failure;
		}

		if (mp_ScriptRegistrationMethod != EScriptRegistrationMethod_None)
		{
			if (fp_AddToRunlevels(_Params) == EActionResult_Failure)
				return EActionResult_Failure;
		}
		else
			mp_pOwner->f_ReportInformation("Add Daemon", NStr::CStr::CFormat("Please add {} to any desired runlevel init scripts manually.") << ScriptFilePath);

		return EActionResult_Success;
	}

	EActionResult CScript::f_Remove(CDaemonParams const &_Params)
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		NStr::CStr ScriptFilePath = fp_GetScriptPath(_Params);

		bool bDaemonExists;
		if (f_Exists(_Params, bDaemonExists) == EActionResult_Failure)
			return EActionResult_Failure;

		if (!bDaemonExists)
		{
			mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Daemon is not installed at '{}' so it has not been removed") << ScriptFilePath);
			return EActionResult_Success;
		}

		if (f_Stop(_Params, true) == EActionResult_Failure)
			return EActionResult_Failure;

		if (mp_ScriptRegistrationMethod != EScriptRegistrationMethod_None)
		{
			if (fp_RemoveFromRunlevels(_Params) == EActionResult_Failure)
				return EActionResult_Failure;
		}
		else
			mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Please remove {} from all runlevel init scripts manually.") << ScriptFilePath);

		try
		{
			NFile::CFile::fs_DeleteFile(ScriptFilePath);
			fp_DeleteLauncher(_Params);
			NStr::CStr Error;
			if (!_Params.f_RemoveDaemonModeFile(Error))
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to remove daemon mode file: {}") << Error);

			mp_pOwner->f_ReportInformation("Remove Daemon", NStr::CStr::CFormat("Successfully removed daemon from {}") << ScriptFilePath);
			return EActionResult_Success;
		}
		catch (NFile::CExceptionFile &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to remove daemon at {}: {}\nPerhaps you need to use sudo?") << ScriptFilePath << _Exception.f_GetErrorStr());
		}

		return EActionResult_Failure;
	}

	bool CScript::f_SupportsAutoRestart() const
	{
		return false;
	}

	EActionResult CScript::f_Update(CDaemonParams const &_Params)
	{
		return fp_UpdateLauncher(_Params);
	}

	EActionResult CScript::f_Exists(CDaemonParams const &_Params, bool &_bExists) const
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
