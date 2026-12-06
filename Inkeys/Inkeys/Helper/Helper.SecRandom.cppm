module;

#include "../../IdtMain.h"

#include <chrono>
#include <sstream>
#include <string_view>
#include "NamedPipe.h"

#undef max
#undef min

export module Inkeys.Helper.SecRandom;

import Inkeys.Conv.Text;

namespace
{
	constexpr std::wstring_view kDefaultIpcName = L"SecRandom.secrandom";
	constexpr std::wstring_view kDefaultQuickDrawUrl = L"secrandom://roll_call/quick_draw";

	void LogFailure(const std::wstring& message)
	{
		Inkeys::Log::Warn(Inkeys::Log::Module::Main, "安全随机数: {}", utf16ToUtf8(message));
	}

	void AssignError(std::wstring* errorMessage, const std::wstring& message, bool log = true)
	{
		if (errorMessage) *errorMessage = message;
		if (log) LogFailure(message);
	}

	std::wstring FormatWindowsErrorMessage(DWORD errorCode)
	{
		LPWSTR buffer = nullptr;
		const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
		DWORD length = FormatMessageW(flags, nullptr, errorCode, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);

		std::wstring message;
		if (length != 0 && buffer != nullptr)
		{
			message.assign(buffer, length);
			while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' ' || message.back() == L'\t'))
			{
				message.pop_back();
			}
		}
		else
		{
			message = L"Windows error " + std::to_wstring(errorCode);
		}

		if (buffer) LocalFree(buffer);
		return message;
	}

	std::wstring FormatErrorCode(DWORD errorCode)
	{
		std::wstringstream stream;
		stream << L"0x" << std::uppercase << std::hex;
		stream.width(8);
		stream.fill(L'0');
		stream << errorCode;
		return stream.str();
	}

	std::wstring FormatWindowsErrorDetail(DWORD errorCode)
	{
		return FormatErrorCode(errorCode) + L" (" + FormatWindowsErrorMessage(errorCode) + L")";
	}

	std::string TrimAsciiWhitespace(std::string text)
	{
		auto isSpace = [](unsigned char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; };

		while (!text.empty() && isSpace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
		while (!text.empty() && isSpace(static_cast<unsigned char>(text.back()))) text.pop_back();
		return text;
	}

	bool ConnectPipe(std::wstring_view ipcName, const std::chrono::steady_clock::time_point& deadline,
		Inkeys::NamedPipe::UniqueHandle& pipeHandle, const Inkeys::NamedPipe::PipeCancellation& cancellation,
		std::wstring* errorMessage)
	{
		const DWORD error = Inkeys::NamedPipe::Connect(ipcName, deadline, pipeHandle, cancellation);
		if (error == ERROR_SUCCESS) return true;
		if (error == ERROR_OPERATION_ABORTED)
			AssignError(errorMessage, L"SecRandom IPC 请求已取消。", false);
		else if (error == ERROR_FILE_NOT_FOUND)
			AssignError(errorMessage, L"SecRandom IPC 通道不存在，请确认 SecRandom 已运行并启用了 URL IPC。");
		else
			AssignError(errorMessage, L"连接 SecRandom IPC 通道失败: " + FormatWindowsErrorDetail(error) + L"。");
		return false;
	}

	bool WriteAll(HANDLE pipeHandle, const char* buffer, size_t length,
		const std::chrono::steady_clock::time_point& deadline,
		const Inkeys::NamedPipe::PipeCancellation& cancellation, std::wstring* errorMessage)
	{
		const auto result = Inkeys::NamedPipe::WriteAll(pipeHandle, std::string_view(buffer, length), deadline, cancellation);
		if (result.error == ERROR_SUCCESS) return true;
		AssignError(errorMessage, L"写入 SecRandom IPC 管道失败: "
			+ FormatWindowsErrorDetail(result.error)
			+ (result.quarantined ? L"；取消仍未完成，已隔离请求并暂停新 I/O。" : L""),
			result.quarantined || result.error != ERROR_OPERATION_ABORTED);
		return false;
	}

	bool ReadResponseLine(HANDLE pipeHandle, std::string& responseLine,
		const std::chrono::steady_clock::time_point& deadline,
		const Inkeys::NamedPipe::PipeCancellation& cancellation, std::wstring* errorMessage)
	{
		responseLine.clear();
		while (true)
		{
			auto result = Inkeys::NamedPipe::TransferPipe(pipeHandle,
				nullptr, 512, deadline, cancellation);
			if (!result.data.empty())
			{
				responseLine.append(result.data.data(), result.data.size());
				if (responseLine.find('\n') != string::npos) break;
			}
			if (result.error == ERROR_SUCCESS)
			{
				if (result.transferred == 0) break;
				continue;
			}
			if (result.error == ERROR_MORE_DATA) continue;
			if (result.error == ERROR_BROKEN_PIPE) break;
			AssignError(errorMessage, L"读取 SecRandom IPC 响应失败: " + FormatWindowsErrorDetail(result.error)
				+ (result.quarantined ? L"；取消仍未完成，已隔离请求并暂停新 I/O。" : L""),
				result.quarantined || result.error != ERROR_OPERATION_ABORTED);
			return false;
		}

		if (responseLine.empty())
		{
			AssignError(errorMessage, L"SecRandom IPC 返回了空响应。");
			return false;
		}

		size_t newlinePos = responseLine.find('\n');
		if (newlinePos != string::npos) responseLine.resize(newlinePos);
		responseLine = TrimAsciiWhitespace(responseLine);
		if (responseLine.empty())
		{
			AssignError(errorMessage, L"SecRandom IPC 返回了空白响应。");
			return false;
		}

		return true;
	}
}

export namespace Inkeys::SecRandom
{
	bool SendUrl(std::wstring_view url, std::wstring* errorMessage = nullptr, DWORD timeoutMs = 5000, std::stop_token token = {})
	{
		Inkeys::NamedPipe::PipeCancellation cancellation(token);
		if (!cancellation.Valid())
		{
			AssignError(errorMessage, L"创建 SecRandom IPC 取消事件失败。");
			return false;
		}
		Inkeys::NamedPipe::UniqueHandle pipeHandle;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
		if (!ConnectPipe(kDefaultIpcName, deadline, pipeHandle, cancellation, errorMessage)) return false;

		Json::Value request(Json::objectValue);
		request["type"] = Json::Value("url");
		request["payload"]["url"] = Json::Value(utf16ToUtf8(url));

		Json::StreamWriterBuilder writer;
		writer["indentation"] = "";
		std::string requestJson = Json::writeString(writer, request);
		requestJson.push_back('\n');

		if (!WriteAll(pipeHandle.Get(), requestJson.data(), requestJson.size(), deadline, cancellation, errorMessage)) return false;

		std::string responseJson;
		if (!ReadResponseLine(pipeHandle.Get(), responseJson, deadline, cancellation, errorMessage)) return false;

		Json::CharReaderBuilder reader;
		reader["collectComments"] = false;

		Json::Value response;
		std::istringstream responseStream(responseJson);
		std::string parseErrors;
		if (!Json::parseFromStream(reader, responseStream, &response, &parseErrors))
		{
			AssignError(errorMessage, L"SecRandom IPC 返回了无法解析的响应。");
			return false;
		}

		if (!response.isMember("success") || !response["success"].isBool())
		{
			AssignError(errorMessage, L"SecRandom IPC 返回缺少 success 字段的响应。");
			return false;
		}

		if (!response["success"].asBool())
		{
			AssignError(errorMessage, L"SecRandom IPC 调用失败。");
			return false;
		}

		if (errorMessage) errorMessage->clear();
		return true;
	}

	bool OpenQuickDraw(std::wstring* errorMessage = nullptr, DWORD timeoutMs = 5000, std::stop_token token = {})
	{
		return SendUrl(kDefaultQuickDrawUrl, errorMessage, timeoutMs, token);
	}
}
