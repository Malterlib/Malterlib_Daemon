// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Daemon_PlatformImp_Linux_Launcher.h"

#define DLauncherDirectory "/etc/malterlib-daemon"

namespace NMib::NDaemon
{
	static constexpr ch8 const *gc_pLauncherScript = R"-----(
PIDDIRECTORY="/var/run/malterlib-daemon/$NAME"
PIDFILE="$PIDDIRECTORY/$NAME.pid"
OUTPUT="$PIDDIRECTORY/output"

# A process that exited but has a parent that does not wait for it, as in some containers, is not alive. Only look once, since the process
# can disappear at any moment.
is_alive()
{
	[ -n "$1" ] && grep -q "^State:.[^XZ]" "/proc/$1/status" 2> /dev/null
}

is_running()
{
	[ -s "$PIDFILE" ] && is_alive "$(cat "$PIDFILE")"
}

require_root()
{
	[ "$(id -u)" = 0 ] && return 0
	echo "Only root can $1 $NAME" >&2
	return 4
}

# The time since the system started in hundredths of a second, which /proc/uptime has with two decimals
read_time()
{
	read -r Uptime Idle < /proc/uptime
	Now=$((${Uptime%.*} * 100 + 1${Uptime#*.} - 100)) # The 1 keeps a leading zero from making the number octal
}

# Wait for the process $1 to exit, for $2 seconds
wait_exit()
{
	read_time
	End=$((Now + $2 * 100))
	while is_alive "$1"; do
		read_time
		[ "$Now" -lt "$End" ] || return 1
		sleep 0.1
	done
}

start()
{
	require_root start || return $?

	if is_running; then
		echo "$NAME is already running"
		return 0
	fi

	if [ ! -x "$DAEMON" ]; then
		echo "$DAEMON is not installed" >&2
		return 5
	fi

	Mask=$(umask)
	umask 022
	mkdir -p "$PIDDIRECTORY" && cd "$(dirname "$DAEMON")" || return 1

	# One limit that can't be raised must not keep the others from being raised
	for Limit in $LIMITS; do
		prlimit --pid $$ "$Limit" 2> /dev/null
	done
	[ "$NICE" = 0 ] || renice -n "$NICE" -p $$ > /dev/null

	set -- "$DAEMON" -Service "$NAME" --OutputPID

	# Every distribution has chroot. It also sets the supplementary groups of the user, and is replaced by the daemon
	if [ -n "$DAEMON_USER$DAEMON_GROUP" ]; then
		set -- chroot --userspec="$DAEMON_USER${DAEMON_GROUP:+:$DAEMON_GROUP}" --skip-chdir / "$@"
	fi
	if [ -n "$DAEMON_USER" ]; then
		# Without the account, chroot takes a name with a dot for a user and a group
		if ! Account=$(getent passwd "$DAEMON_USER"); then
			echo "There is no user $DAEMON_USER" >&2
			return 1
		fi
		HOME=$(printf '%s\n' "$Account" | cut -d : -f 6)
		USER=$DAEMON_USER
		LOGNAME=$DAEMON_USER
		export HOME USER LOGNAME
	fi

	rm -f "$OUTPUT"
	mkfifo -m 600 "$OUTPUT" || return 1

	# The shell ignores these signals in what it starts in the background, and the daemon would pass that on to its own processes
	(umask "$Mask"; exec env --default-signal=INT,QUIT setsid "$@") < /dev/null > "$OUTPUT" 2>&1 &
	Process=$!

	# With --OutputPID the daemon writes a line with this ID once it runs
	Started="bdda0079-b6eb-41ac-88d0-01b50e8be939"
	Reported=$(timeout 30 sed "/^$Started /q" "$OUTPUT")
	rm -f "$OUTPUT"

	case "$Reported" in
		*"$Started "*) ;;
		*)
			kill -KILL $Process 2> /dev/null
			echo "$NAME did not start: $Reported" >&2
			return 1
			;;
	esac

	if ! echo $Process > "$PIDFILE"; then
		kill -KILL $Process
		rm -f "$PIDFILE"
		return 1
	fi
}

# Without root the daemon would stop, but not start again in a restart
stop()
{
	require_root stop || return $?

	if ! is_running; then
		rm -f "$PIDFILE"
		echo "$NAME is not running"
		return 0
	fi

	Process=$(cat "$PIDFILE")
	kill -TERM "$Process" || ! is_alive "$Process" || return 1

	if ! wait_exit "$Process" "$STOPTIMEOUT"; then
		kill -KILL "$Process"

		# A process that waits for I/O in the kernel stays, and must not hold up a shutdown of the system
		if ! wait_exit "$Process" 5; then
			echo "$NAME is still running after it was killed" >&2
			return 1
		fi
	fi

	rm -f "$PIDFILE"
}

status()
{
	if is_running; then
		echo "$NAME is running"
		return 0
	fi

	echo "$NAME is not running"
	[ -e "$PIDFILE" ] && return 1
	return 3
}

case "$1" in
	start|stop|status)
		"$1"
		;;
	*)
		echo "Usage: $0 {start|stop|status}" >&2
		exit 2
		;;
esac
)-----";

	CDaemonSystemInterfaceLauncher::CDaemonSystemInterfaceLauncher(CDaemon *_pOwner)
		: CDaemonSystemInterfaceShared(_pOwner, ESupportedFeature_None)
	{
	}

	NStr::CStr CDaemonSystemInterfaceLauncher::fsp_GetLauncherPath(CDaemonParams const &_Params)
	{
		return NStr::CStr::CFormat("{}/{}") << DLauncherDirectory << _Params.f_GetDaemonName();
	}

	// The script that the init script runs as root to start and stop the daemon. The user of the daemon can own the directory of the program and
	// replace the program, so root must not run it. The launcher is outside that directory, and changes to the user before it runs the program.
	NStr::CStr CDaemonSystemInterfaceLauncher::fsp_CreateLauncherFromParams(CDaemonParams const &_Params)
	{
		NStr::CStr Script = "#!/bin/sh\n\n";

		Script += "# Starts, stops and checks a daemon for its init script. It changes to the user of the daemon before it runs the program\n\n";

		Script += "PATH=/sbin:/usr/sbin:/bin:/usr/bin\n";
		Script += NStr::CStr::CFormat("NAME={}\n") << NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetDaemonName());
		Script += NStr::CStr::CFormat("DAEMON={}\n") << NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetExecutablePath());
		Script += NStr::CStr::CFormat("DAEMON_USER={}\n") << NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetRunAsUser());
		Script += NStr::CStr::CFormat("DAEMON_GROUP={}\n") << NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetRunAsGroup());
		Script += NStr::CStr::CFormat("STOPTIMEOUT={}\n") << _Params.f_GetMaxShutdownSeconds();

		// io_uring rings are charged against RLIMIT_MEMLOCK, whose default ceiling of a few megabytes makes the io loops fall back to epoll. Only the
		// hard limits are lifted, as the process raises its own soft limits at startup
		auto PriorityGrant = NSys::fg_Process_GetLinuxPriorityGrant(_Params.f_GetExecutionPriority());
		NStr::CStr Limits = NStr::CStr::CFormat("--memlock=:unlimited --nice=:{}") << PriorityGrant.m_NiceLimit;
		if (PriorityGrant.m_RealTimePriorityLimit)
			Limits += NStr::CStr::CFormat(" --rtprio=:{}") << PriorityGrant.m_RealTimePriorityLimit;

		Script += NStr::CStr::CFormat("LIMITS='{}'\n") << Limits;
		Script += NStr::CStr::CFormat("NICE={}\n") << PriorityGrant.m_StartNice;
		Script += gc_pLauncherScript;

		return Script;
	}

	bool CDaemonSystemInterfaceLauncher::fp_IsLauncherThisExecutable(CDaemonParams const &_Params) const
	{
		NStr::CStr LauncherPath = fsp_GetLauncherPath(_Params);
		NStr::CStr Contents;

		try
		{
			if (NFile::CFile::fs_FileExists(LauncherPath, NFile::EFileAttrib_File))
				Contents = NFile::CFile::fs_ReadStringFromFile(LauncherPath, true);
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to read existing file: {}") << _Exception.f_GetErrorStr());
			return false;
		}

		NStr::CStr ExpectedLine = NStr::CStr::CFormat("DAEMON={}") << NStr::fg_StrEscapeBashSingleQuotes(_Params.f_GetExecutablePath());
		for (auto &Line : Contents.f_SplitLine<true>())
		{
			if (Line == ExpectedLine)
				return true;
		}

		mp_pOwner->f_ReportError(NStr::CStr::CFormat("Daemon name is already in use, and '{}' does not start '{}'") << LauncherPath << _Params.f_GetExecutablePath());
		return false;
	}

	void CDaemonSystemInterfaceLauncher::fp_WriteLauncher(CDaemonParams const &_Params) const
	{
		// Only root can write, regardless of the umask
		auto FileAttributes
			= NFile::EFileAttrib_UnixAttributesValid | NFile::EFileAttrib_UserRead | NFile::EFileAttrib_UserWrite | NFile::EFileAttrib_GroupRead | NFile::EFileAttrib_EveryoneRead
		;
		auto DirectoryAttributes = FileAttributes | NFile::EFileAttrib_UserExecute | NFile::EFileAttrib_GroupExecute | NFile::EFileAttrib_EveryoneExecute;

		NStr::CStr Directory = DLauncherDirectory;
		NFile::CFile::fs_CreateDirectory(Directory, DirectoryAttributes, DirectoryAttributes);
		NFile::CFile::fs_SetAttributes(Directory, DirectoryAttributes);
		NFile::CFile::fs_WriteStringToFile(fsp_GetLauncherPath(_Params), fsp_CreateLauncherFromParams(_Params), false, FileAttributes);
	}

	void CDaemonSystemInterfaceLauncher::fp_DeleteLauncher(CDaemonParams const &_Params) const
	{
		NStr::CStr LauncherPath = fsp_GetLauncherPath(_Params);
		if (NFile::CFile::fs_FileExists(LauncherPath, NFile::EFileAttrib_File))
			NFile::CFile::fs_DeleteFile(LauncherPath);
	}

	EActionResult CDaemonSystemInterfaceLauncher::fp_UpdateLauncher(CDaemonParams const &_Params) const
	{
		if (!fp_CheckParamsSupported(_Params))
			return EActionResult_Failure;

		bool bExists;
		if (f_Exists(_Params, bExists) == EActionResult_Failure)
			return EActionResult_Failure;

		if (!bExists)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Daemon '{}' is not installed so it has not been updated") << _Params.f_GetDaemonName());
			return EActionResult_Failure;
		}

		if (!fp_IsLauncherThisExecutable(_Params))
			return EActionResult_Failure;

		return fp_UpdateMaxShutdownTime(_Params, fsp_GetLauncherPath(_Params), "STOPTIMEOUT=");
	}
}
