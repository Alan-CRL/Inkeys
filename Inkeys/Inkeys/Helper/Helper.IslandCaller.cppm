module;

#include "NamedPipe.h"

export module Inkeys.Helper.IslandCaller;

namespace
{
	constexpr std::wstring_view kPipeName = L"IslandCaller.Lite";
	constexpr std::string_view kRequest = R"({"jsonrpc":"2.0","version":"1.0","method":"getRandomStudent","params":{"clientName":"AlanCRL.Inkeys3","count":1,"gender":"all","notify":true},"id":1})";
}

export namespace Inkeys::IslandCaller
{
	// 单次点名：响应读至 EOF 后丢弃，外部 IPC 的任何失败均不传播。
	void Call(std::stop_token token = {}) noexcept
	{
		try
		{
			NamedPipe::PipeCancellation cancellation(token);
			NamedPipe::UniqueHandle pipe;
			const auto connectDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
			if (NamedPipe::Connect(kPipeName, connectDeadline, pipe, cancellation) != ERROR_SUCCESS) return;

			// 文档要求一条完整的管道消息；短写不能拆成第二条消息重发。
			constexpr auto responseDeadline = (NamedPipe::PipeDeadline::max)();
			const auto sent = NamedPipe::TransferPipe(pipe.Get(), kRequest.data(), kRequest.size(),
				responseDeadline, cancellation);
			if (sent.error != ERROR_SUCCESS || sent.transferred != kRequest.size()) return;
			(void)NamedPipe::DiscardUntilEof(pipe.Get(), responseDeadline, cancellation);
		}
		catch (...) {}
	}
}
