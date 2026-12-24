#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

#include "PptSettingsPersistence.h"

// 把内嵌资源写成文件并在加载前逐字节核对。返回的句柄禁止他人改写，须持有到 LoadLibrary 返回。
inline bool PublishEmbeddedResourceFileAtomically(const std::wstring& path,
	LPCWSTR type, LPCWSTR name) noexcept
{
	const HRSRC resource = FindResourceW(nullptr, name, type);
	if (!resource) return false;
	const DWORD size = SizeofResource(nullptr, resource);
	const HGLOBAL loaded = LoadResource(nullptr, resource);
	const auto* bytes = loaded
		? static_cast<const char*>(LockResource(loaded)) : nullptr;
	if (!bytes || !size) return false;
	const DWORD attributes = GetFileAttributesW(path.c_str());
	if (attributes != INVALID_FILE_ATTRIBUTES)
	{
		if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
			return false;
	}
	else
	{
		const DWORD error = GetLastError();
		if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
			return false;
	}
	try
	{
		// 同目录新临时文件完整写入后再发布，失败不截断原 DLL。
		return Inkeys::PptSettings::WriteAtomically(path,
			std::string(bytes, size));
	}
	catch (...) { return false; }
}

inline HANDLE OpenVerifiedEmbeddedResourceFile(const std::wstring& path,
	LPCWSTR type, LPCWSTR name) noexcept
{
	const HRSRC resource = FindResourceW(nullptr, name, type);
	if (!resource) return INVALID_HANDLE_VALUE;
	const DWORD expectedSize = SizeofResource(nullptr, resource);
	const HGLOBAL loaded = LoadResource(nullptr, resource);
	const auto* expected = loaded
		? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
	if (!expected || !expectedSize) return INVALID_HANDLE_VALUE;
	const DWORD attributes = GetFileAttributesW(path.c_str());
	if (attributes == INVALID_FILE_ATTRIBUTES ||
		(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
		return INVALID_HANDLE_VALUE;
	// 验证时独占写入/删除共享权，并保持句柄到 LoadLibrary 返回。
	HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
		nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (file == INVALID_HANDLE_VALUE) return file;
	BY_HANDLE_FILE_INFORMATION info = {};
	LARGE_INTEGER actualSize = {};
	if (!GetFileInformationByHandle(file, &info) ||
		(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
		!GetFileSizeEx(file, &actualSize) || actualSize.QuadPart != expectedSize)
	{
		CloseHandle(file);
		return INVALID_HANDLE_VALUE;
	}
	std::array<unsigned char, 64 * 1024> buffer = {};
	DWORD offset = 0;
	while (offset < expectedSize)
	{
		const DWORD count = (std::min)(static_cast<DWORD>(buffer.size()),
			expectedSize - offset);
		DWORD read = 0;
		if (!ReadFile(file, buffer.data(), count, &read, nullptr) ||
			read != count || std::memcmp(buffer.data(), expected + offset, count) != 0)
		{
			CloseHandle(file);
			return INVALID_HANDLE_VALUE;
		}
		offset += count;
	}
	return file;
}

inline HANDLE EnsureVerifiedEmbeddedResourceFile(const std::wstring& path,
	LPCWSTR type, LPCWSTR name) noexcept
{
	// 正确的只读文件可直接复用；验证获得的 read pin 仍须持有到 LoadLibrary 返回。
	const HANDLE verified = OpenVerifiedEmbeddedResourceFile(path, type, name);
	if (verified != INVALID_HANDLE_VALUE) return verified;
	if (!PublishEmbeddedResourceFileAtomically(path, type, name))
		return INVALID_HANDLE_VALUE;
	return OpenVerifiedEmbeddedResourceFile(path, type, name);
}
