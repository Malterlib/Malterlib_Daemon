// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
#include <Mib/Daemon/Daemon>

namespace NMib::NDaemon
{
	struct CDaemonSystemInterface
	{
		virtual ~CDaemonSystemInterface();

		virtual EActionResult f_Start(CDaemonParams const &_Params) = 0;
		virtual EActionResult f_Stop(CDaemonParams const &_Params, bool _bWait = false) = 0;
		virtual EActionResult f_Restart(CDaemonParams const &_Params, bool _bWait = false) = 0;

		virtual EActionResult f_Add(CDaemonParams const &_Params, bool _bCheckForExisting = false) = 0;
		virtual EActionResult f_Remove(CDaemonParams const &_Params) = 0;
		virtual EActionResult f_Update(CDaemonParams const &_Params) = 0;

		virtual EActionResult f_Exists(CDaemonParams const &_Params, bool &_bExists) const = 0;

		virtual bool f_SupportsAutoRestart() const = 0;
	};
}
