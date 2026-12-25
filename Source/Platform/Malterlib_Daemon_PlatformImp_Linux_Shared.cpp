// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "Malterlib_Daemon_PlatformImp_Linux_Shared.h"

namespace NMib::NDaemon
{
	CDaemonSystemInterfaceShared::CDaemonSystemInterfaceShared(CDaemon *_pOwner, ESupportedFeature _SupportedFeatures)
		: mp_pOwner(_pOwner)
		, mp_SupportedFeatures(_SupportedFeatures)
	{
	}

	bool CDaemonSystemInterfaceShared::fp_CheckParamsSupported(CDaemonParams const &_Params) const
	{
		bool bRet = true;

		if (CDaemon::fs_SupportedFeatures() & EDaemonFeature_EscapedPathBroken)
		{
			if (NStr::fg_StrEscapeBashQuotesNeeded(NStr::CStr(NMib::NFile::CFile::fs_GetProgramDirectory())))
			{
				mp_pOwner->f_ReportError("The daemon is in a directory with characters (for example space) that are unsupported on this Linux distribution");
				bRet = false;
			}
		}

		if (CDaemon::fs_SupportedFeatures() & EDaemonFeature_EscapeCharBroken)
		{
			if (NStr::CStr(NMib::NFile::CFile::fs_GetProgramDirectory()).f_FindChars("\"$`\\") >= 0)
			{
				mp_pOwner->f_ReportError("The daemon is in a directory with characters (\", $, `, \\) that are unsupported on this Linux distribution");
				bRet = false;
			}
		}

		if (!_Params.f_GetDaemonGroup().f_IsEmpty())
		{
			mp_pOwner->f_ReportError("Daemon groups are not supported on this platform");
			bRet = false;
		}
		if (_Params.f_GetInteractive())
		{
			mp_pOwner->f_ReportError("Interactive services are not supported on this platform");
			bRet = false;
		}
		switch (_Params.f_GetDaemonMode())
		{
		case EDaemonMode_AllUsers:
			{
				if (!(mp_SupportedFeatures & ESupportedFeature_AllUsers))
				{
					mp_pOwner->f_ReportError("User services (-AllUsers) are not supported on this platform");
					bRet = false;
				}
			}
			break;
		case EDaemonMode_LocalUser:
			{
				if (!(mp_SupportedFeatures & ESupportedFeature_LocalUser))
				{
					mp_pOwner->f_ReportError("Local user services (-LocalUser) are not supported on this platform");
					bRet = false;
				}
			}
			break;
		case EDaemonMode_Global: break;
		}

		if (!_Params.f_GetDaemonDependencies().f_IsEmpty())
		{
			mp_pOwner->f_ReportError("Daemon dependencies are not supported on this platform");
			bRet = false;
		}

		return bRet;
	}

	// Replace the line that starts with the prefix in the definition of an installed daemon and keep everything else in the file.
	auto CDaemonSystemInterfaceShared::fp_UpdateMaxShutdownTime(CDaemonParams const &_Params, NStr::CStr const &_DefinitionPath, NStr::CStr const &_LinePrefix) const -> EActionResult
	{
		try
		{
			if (!NFile::CFile::fs_FileExists(_DefinitionPath, NFile::EFileAttrib_File))
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Daemon file does not exist: {}") << _DefinitionPath);
				return EActionResult_Failure;
			}

			NStr::CStr Contents = NFile::CFile::fs_ReadStringFromFile(_DefinitionPath, true);

			// The line break added before the contents finds a match on the first line, and makes the position that of the line
			aint iLine = ("\n" + Contents).f_Find("\n" + _LinePrefix);
			if (iLine < 0)
			{
				mp_pOwner->f_ReportError(NStr::CStr::CFormat("Unable to find the max shutdown time in {}") << _DefinitionPath);
				return EActionResult_Failure;
			}

			NStr::CStr Rest = Contents.f_Extract(iLine);
			aint LineLength = Rest.f_Find("\n");
			if (LineLength < 0)
				LineLength = Rest.f_GetLen();

			NStr::CStr NewContents = Contents.f_Left(iLine);
			NewContents += NStr::CStr::CFormat("{}{}") << _LinePrefix << _Params.f_GetMaxShutdownSeconds();
			NewContents += Rest.f_Extract(LineLength);

			// Without attributes, opening a file for writing resets its permissions, and init scripts must stay executable
			NFile::EFileAttrib Attributes = NFile::CFile::fs_GetAttributes(_DefinitionPath) | NFile::EFileAttrib_UnixAttributesValid;
			NFile::CFile::fs_WriteStringToFile(_DefinitionPath, NewContents, false, Attributes);
		}
		catch (NFile::CExceptionFile const &_Exception)
		{
			mp_pOwner->f_ReportError(NStr::CStr::CFormat("Failed to update daemon at {}: {}\nPerhaps you need to use sudo?") << _DefinitionPath << _Exception.f_GetErrorStr());
			return EActionResult_Failure;
		}

		mp_pOwner->f_ReportInformation("Update Daemon", NStr::CStr::CFormat("Successfully updated daemon at {}") << _DefinitionPath);
		return EActionResult_Success;
	}
}
