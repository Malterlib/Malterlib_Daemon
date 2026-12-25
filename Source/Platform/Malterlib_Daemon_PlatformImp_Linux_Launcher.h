// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
#include "Malterlib_Daemon_PlatformImp_Linux_Shared.h"

namespace NMib::NDaemon
{
	struct CDaemonSystemInterfaceLauncher : public CDaemonSystemInterfaceShared
	{
	protected:
		CDaemonSystemInterfaceLauncher(CDaemon *_pOwner);

		static NStr::CStr fsp_GetLauncherPath(CDaemonParams const &_Params);
		static NStr::CStr fsp_CreateLauncherFromParams(CDaemonParams const &_Params);

		bool fp_IsLauncherThisExecutable(CDaemonParams const &_Params) const;
		void fp_WriteLauncher(CDaemonParams const &_Params) const;
		void fp_DeleteLauncher(CDaemonParams const &_Params) const;
		EActionResult fp_UpdateLauncher(CDaemonParams const &_Params) const;
	};
}
