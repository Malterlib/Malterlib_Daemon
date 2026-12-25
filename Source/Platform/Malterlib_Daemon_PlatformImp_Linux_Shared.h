// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
#include <Mib/Daemon/Daemon>

#include "Malterlib_Daemon_PlatformImp_Linux_Interface.h"

namespace NMib::NDaemon
{
	struct CDaemonSystemInterfaceShared : public CDaemonSystemInterface
	{
	protected:
		enum ESupportedFeature
		{
			ESupportedFeature_None        = 0
			, ESupportedFeature_LocalUser = DMibBit(0)
			, ESupportedFeature_AllUsers  = DMibBit(1)
		};

		CDaemonSystemInterfaceShared(CDaemon *_pOwner, ESupportedFeature _SupportedFeatures);

		bool fp_CheckParamsSupported(CDaemonParams const &_Params) const;
		EActionResult fp_UpdateMaxShutdownTime(CDaemonParams const &_Params, NStr::CStr const &_DefinitionPath, NStr::CStr const &_LinePrefix) const;

		CDaemon *mp_pOwner;
		ESupportedFeature mp_SupportedFeatures = ESupportedFeature_None;
	};
}
