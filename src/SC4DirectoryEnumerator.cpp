/*
 * This file is part of sc4-dbpf-loading, a DLL Plugin for SimCity 4 that
 * optimizes the DBPF loading.
 *
 * Copyright (C) 2024, 2025, 2026 Nicholas Hayes
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation, under
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, see <https://www.gnu.org/licenses/>.
 */

#include "SC4DirectoryEnumerator.h"
#include "Logger.h"
#include "PathUtil.h"
#include "StringConversion.h"
#include "StringViewUtil.h"
#include <format>
#include <stdexcept>
#include <Windows.h>
#include "wil/resource.h"
#include "wil/result.h"
#include "wil/filesystem.h"
#include "wil/win32_helpers.h"
#include "boost/algorithm/string.hpp"

using namespace std::string_view_literals;

namespace
{
	cRZBaseString CreateUtf8FilePath(const std::wstring& root, const std::wstring_view& fileName)
	{
		const std::wstring nativePath = PathUtil::Combine(PathUtil::RemoveExtendedPathPrefix(root), fileName);

		return StringConversion::FromUtf16(nativePath);
	}

	void LogWin32Error(
		const char* win32MethodName,
		DWORD error,
		const std::wstring& fileName)
	{
		const cRZBaseString fileNameAsUtf8 = StringConversion::FromUtf16(PathUtil::RemoveExtendedPathPrefix(fileName));

		Logger::GetInstance().WriteLineFormatted(
			LogLevel::Error,
			"{0} failed with error code {1}. Path={2}",
			win32MethodName,
			error,
			fileNameAsUtf8.ToChar());
	}

	bool DatFilesPredicate(const std::wstring_view& fileName)
	{
		return boost::iends_with(fileName, L".DAT"sv);
	}

	bool SC4FilesPredicate(const std::wstring_view& fileName)
	{
		bool result = false;

		const std::wstring_view extension = PathUtil::GetExtension(fileName);

		if (!extension.empty())
		{
			result = boost::istarts_with(extension, L".SC4"sv);
		}
		else
		{
			// Files without an extension are treated as potential .SC4* files, there
			// are released plugins that don't have a file extension.
			// For example, Bosham Church by mintoes
			//
			// If the file is not a DBPF file, it will fail the signature check that the game
			// performs when loading DBPF files and the plugin will log it as an error.
			result = true;
		}

		return result;
	}

	typedef bool(*FileNamePredicate)(const std::wstring_view& fileName);

	std::wstring GetSearchDirectoryPath(const std::wstring& directory, bool normalizeExtendedPath)
	{
		if (PathUtil::MustAddExtendedPathPrefix(directory))
		{
			std::wstring extendedPath = PathUtil::AddExtendedPathPrefix(directory);

			if (normalizeExtendedPath)
			{
				// The extended path must be normalized because the OS won't do it for us.
				// We only do this for the top-level directory, because if it is normalized
				// any sub directories will also be valid.
				extendedPath = PathUtil::Normalize(extendedPath);
			}

			return extendedPath;
		}

		return directory;
	}

	void NativeScanDirectoryRecursive(
		const std::wstring& directory,
		bool normalizeExtendedPath,
		std::vector<cRZBaseString>& files,
		FileNamePredicate Predicate)
	{
		std::vector<std::wstring> subFolders;

		WIN32_FIND_DATAW findData{};

		const std::wstring searchDirectory = GetSearchDirectoryPath(directory, normalizeExtendedPath);
		const std::wstring searchPattern = PathUtil::Combine(searchDirectory, L"*"sv);

		wil::unique_hfind findHandle(FindFirstFileExW(
			searchPattern.c_str(),
			FindExInfoBasic,
			&findData,
			FindExSearchNameMatch,
			nullptr,
			0));

		if (findHandle)
		{
			do
			{
				if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				{
					if (!wil::path_is_dot_or_dotdot(findData.cFileName))
					{
						subFolders.push_back(PathUtil::Combine(directory, std::wstring_view(findData.cFileName)));
					}
				}
				else
				{
					const std::wstring_view fileName(findData.cFileName);

					if (Predicate(fileName))
					{
						files.push_back(CreateUtf8FilePath(directory, fileName));
					}
				}
			} while (FindNextFileW(findHandle.get(), &findData));

			DWORD lastError = GetLastError();

			if (lastError != ERROR_SUCCESS && lastError != ERROR_NO_MORE_FILES)
			{
				LogWin32Error("FindNextFileW", lastError, searchDirectory);
			}
		}
		else
		{
			DWORD lastError = GetLastError();

			if (lastError != ERROR_SUCCESS && lastError != ERROR_NO_MORE_FILES)
			{
				LogWin32Error("FindFirstFileExW", lastError, searchDirectory);
			}
		}

		// Recursively search the sub-directories.
		for (const auto& path : subFolders)
		{
			NativeScanDirectoryRecursive(path, false, files, Predicate);
		}
	}

	void DBPFFileScanDirectoryRecursive(
		const std::wstring& directory,
		bool normalizeExtendedPath,
		std::vector<cRZBaseString>& datFiles,
		std::vector<cRZBaseString>& sc4Files)
	{
		std::vector<std::wstring> subFolders;

		WIN32_FIND_DATAW findData{};

		const std::wstring searchDirectory = GetSearchDirectoryPath(directory, normalizeExtendedPath);
		const std::wstring searchPattern = PathUtil::Combine(searchDirectory, L"*"sv);

		wil::unique_hfind findHandle(FindFirstFileExW(
			searchPattern.c_str(),
			FindExInfoBasic,
			&findData,
			FindExSearchNameMatch,
			nullptr,
			0));

		if (findHandle)
		{
			do
			{
				if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				{
					if (!wil::path_is_dot_or_dotdot(findData.cFileName))
					{
						subFolders.push_back(PathUtil::Combine(directory, std::wstring_view(findData.cFileName)));
					}
				}
				else
				{
					const std::wstring_view fileName(findData.cFileName);

					if (DatFilesPredicate(fileName))
					{
						datFiles.push_back(CreateUtf8FilePath(directory, fileName));
					}
					else if (SC4FilesPredicate(fileName))
					{
						sc4Files.push_back(CreateUtf8FilePath(directory, fileName));
					}
				}
			} while (FindNextFileW(findHandle.get(), &findData));

			DWORD lastError = GetLastError();

			if (lastError != ERROR_SUCCESS && lastError != ERROR_NO_MORE_FILES)
			{
				LogWin32Error("FindNextFileW", lastError, searchDirectory);
			}
		}
		else
		{
			DWORD lastError = GetLastError();

			if (lastError != ERROR_SUCCESS && lastError != ERROR_NO_MORE_FILES)
			{
				LogWin32Error("FindFirstFileExW", lastError, searchDirectory);
			}
		}

		// Recursively search the sub-directories.
		for (const auto& path : subFolders)
		{
			DBPFFileScanDirectoryRecursive(path, false, datFiles, sc4Files);
		}
	}
}

std::vector<cRZBaseString> SC4DirectoryEnumerator::GetDatFiles(const cIGZString& directory)
{
	std::vector<cRZBaseString> files;

	WIN32_FIND_DATAW findData{};

	const std::wstring searchDirectory = GetSearchDirectoryPath(StringConversion::ToUtf16(directory), true);
	const std::wstring searchPattern = PathUtil::Combine(searchDirectory, L"*.DAT"sv);

	wil::unique_hfind findHandle(FindFirstFileExW(
		searchPattern.c_str(),
		FindExInfoBasic,
		&findData,
		FindExSearchNameMatch,
		nullptr,
		0));

	if (findHandle)
	{
		do
		{
			if ((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
			{
				const std::wstring_view fileName(findData.cFileName);

				files.push_back(CreateUtf8FilePath(searchDirectory, fileName));				
			}
		} while (FindNextFileW(findHandle.get(), &findData));

		DWORD lastError = GetLastError();

		if (lastError != ERROR_SUCCESS
			&& lastError != ERROR_FILE_NOT_FOUND
			&& lastError != ERROR_PATH_NOT_FOUND
			&& lastError != ERROR_NO_MORE_FILES)
		{
			LogWin32Error("FindNextFileW", lastError, searchDirectory);
		}
	}
	else
	{
		DWORD lastError = GetLastError();

		if (lastError != ERROR_SUCCESS
			&& lastError != ERROR_FILE_NOT_FOUND
			&& lastError != ERROR_PATH_NOT_FOUND
			&& lastError != ERROR_NO_MORE_FILES)
		{
			LogWin32Error("FindFirstFileExW", lastError, searchDirectory);
		}
	}

	return files;
}

std::vector<cRZBaseString> SC4DirectoryEnumerator::GetDatFilesRecurseSubdirectories(const cIGZString& root)
{
	std::vector<cRZBaseString> files;

	NativeScanDirectoryRecursive(StringConversion::ToUtf16(root), true, files, DatFilesPredicate);

	return files;
}

void SC4DirectoryEnumerator::GetDBPFFilesRecurseSubdirectories(const std::wstring& root, std::vector<cRZBaseString>& datFiles, std::vector<cRZBaseString>& sc4Files)
{
	DBPFFileScanDirectoryRecursive(root, true, datFiles, sc4Files);
}

std::vector<cRZBaseString> SC4DirectoryEnumerator::GetLooseSC4FilesRecurseSubdirectories(const cIGZString& root)
{
	std::vector<cRZBaseString> files;

	NativeScanDirectoryRecursive(StringConversion::ToUtf16(root), true, files, SC4FilesPredicate);

	return files;
}
