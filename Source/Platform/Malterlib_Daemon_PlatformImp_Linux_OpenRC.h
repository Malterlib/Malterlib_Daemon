// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Daemon/Daemon>
#include "Malterlib_Daemon_PlatformImp_Linux_Shared.h"

namespace NMib::NDaemon
{
	struct CDaemon;

	struct COpenRC : public CDaemonSystemInterfaceShared
	{
		COpenRC(CDaemon *_pOwner);

		static bool fs_IsSupported();

		virtual EActionResult f_Start(CDaemonParams const &_Params) override;
		virtual EActionResult f_Stop(CDaemonParams const &_Params, bool _bWait = false) override;
		virtual EActionResult f_Restart(CDaemonParams const &_Params, bool _bWait = false) override;

		virtual EActionResult f_Add(CDaemonParams const &_Params, bool _bCheckForExisting = false) override;
		virtual EActionResult f_Remove(CDaemonParams const &_Params) override;
		virtual EActionResult f_Update(CDaemonParams const &_Params) override;

		virtual EActionResult f_Exists(CDaemonParams const &_Params, bool &_bExists) const override;

		virtual bool f_SupportsAutoRestart() const override;

	private:
		NStr::CStr fp_GetScriptDirectory(EDaemonMode _Mode) const;
		NStr::CStr fp_GetScriptPath(CDaemonParams const &_Params) const;
		bool fp_IsScriptThisExecutable(CDaemonParams const &_Params) const;
		NStr::CStr fp_CreateScriptFromParams(CDaemonParams const &_Params) const;
		bool fp_IsRunning(NStr::CStr const &_ScriptFilePath);
		bool fp_GetStatusAdded(NStr::CStr const &_DaemonName);
		EActionResult fp_AddToRunlevel(NStr::CStr const &_DaemonName);

		NStr::CStr mp_ScriptDirectory;
	};
}
