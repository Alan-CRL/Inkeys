// 兆芯形状纠正杂块探针：只做无窗口 D3D11 离屏操作，不创建 HWND，不修改系统设置。
// 复现 Draw3 合成缓存暂存池（InkHistoryGpu.cpp EnsureItemPool/ClearItemPool/ComposeOperator）的资源形态：
// 256x256x32 的 Texture2DArray（Add: B8G8R8A8_UNORM，Retain: R16_FLOAT），单切片 RTV/SRV，
// 以及覆盖全部 32 片的多切片 RTV 整组清除。逐项读回，判定兆芯驱动在哪一步出错。
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <DirectXPackedVector.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "vs_main.h"
#include "ps_fill.h"
#include "ps_compose.h"
#include "ps_copy.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	constexpr UINT kTile = 256;
	constexpr UINT kSlices = 32; // 与 Draw3 kCompositionLeafItemCount 相同
	constexpr UINT kRounds = 8;
	constexpr DXGI_FORMAT kAddFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
	constexpr DXGI_FORMAT kRetainFormat = DXGI_FORMAT_R16_FLOAT;
	constexpr wchar_t kProbeVersion[] = L"1";

	std::wstring g_report;
	bool g_simulateBrokenClear = false;

	void Out(const std::wstring& text)
	{
		g_report += text;
		HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
		DWORD mode = 0;
		if (handle && handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode))
		{
			DWORD written = 0;
			WriteConsoleW(handle, text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr);
		}
	}

	std::wstring Format(const wchar_t* format, ...)
	{
		wchar_t buffer[2048];
		va_list args;
		va_start(args, format);
		_vsnwprintf_s(buffer, _TRUNCATE, format, args);
		va_end(args);
		return buffer;
	}

	void Line(const wchar_t* format, ...)
	{
		wchar_t buffer[2048];
		va_list args;
		va_start(args, format);
		_vsnwprintf_s(buffer, _TRUNCATE, format, args);
		va_end(args);
		Out(std::wstring(buffer) + L"\r\n");
	}

	// 期望像素：Add 以 0..255 字节表示（按 R,G,B,A），Retain 为浮点。
	struct Pixel
	{
		int r = 0, g = 0, b = 0, a = 0;
		float retain = 1.0f;
	};

	using Expectation = std::function<Pixel(UINT x, UINT y)>;

	struct CheckResult
	{
		size_t mismatches = 0;
		size_t total = 0;
		UINT firstX = 0, firstY = 0;
		Pixel got{}, expected{};
	};

	struct Pool
	{
		ComPtr<ID3D11Texture2D> add, retain;
		std::vector<ComPtr<ID3D11RenderTargetView>> addRTV, retainRTV;
		std::vector<ComPtr<ID3D11ShaderResourceView>> addSRV, retainSRV;
		ComPtr<ID3D11RenderTargetView> addAll, retainAll;
	};

	struct Target
	{
		ComPtr<ID3D11Texture2D> add, retain;
		ComPtr<ID3D11RenderTargetView> addRTV, retainRTV;
	};

	struct Probe
	{
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<ID3D11VertexShader> vs;
		ComPtr<ID3D11PixelShader> psFill, psCompose, psCopy;
		ComPtr<ID3D11Buffer> constants;
		ComPtr<ID3D11SamplerState> sampler;
		ComPtr<ID3D11RasterizerState> raster, rasterScissor;
		ComPtr<ID3D11Texture2D> stagingAdd2D, stagingRetain2D, stagingAddArray, stagingRetainArray;
		std::wstring failure;

		bool Fail(const wchar_t* what, HRESULT hr)
		{
			failure = Format(L"%s 失败（HRESULT 0x%08X）", what, static_cast<unsigned>(hr));
			return false;
		}

		bool Init()
		{
			HRESULT hr = device->CreateVertexShader(g_VSMain, sizeof(g_VSMain), nullptr, &vs);
			if (FAILED(hr)) return Fail(L"CreateVertexShader", hr);
			if (FAILED(hr = device->CreatePixelShader(g_PSFill, sizeof(g_PSFill), nullptr, &psFill)))
				return Fail(L"CreatePixelShader(Fill)", hr);
			if (FAILED(hr = device->CreatePixelShader(g_PSCompose, sizeof(g_PSCompose), nullptr, &psCompose)))
				return Fail(L"CreatePixelShader(Compose)", hr);
			if (FAILED(hr = device->CreatePixelShader(g_PSCopy, sizeof(g_PSCopy), nullptr, &psCopy)))
				return Fail(L"CreatePixelShader(Copy)", hr);

			D3D11_BUFFER_DESC cb = {};
			cb.ByteWidth = 32;
			cb.Usage = D3D11_USAGE_DYNAMIC;
			cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if (FAILED(hr = device->CreateBuffer(&cb, nullptr, &constants))) return Fail(L"CreateBuffer(CB)", hr);

			D3D11_SAMPLER_DESC sd = {};
			sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; // 与 Draw3 operatorSampler 相同
			sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
			sd.MaxLOD = D3D11_FLOAT32_MAX;
			if (FAILED(hr = device->CreateSamplerState(&sd, &sampler))) return Fail(L"CreateSamplerState", hr);

			D3D11_RASTERIZER_DESC rd = {};
			rd.FillMode = D3D11_FILL_SOLID;
			rd.CullMode = D3D11_CULL_NONE;
			rd.DepthClipEnable = TRUE;
			if (FAILED(hr = device->CreateRasterizerState(&rd, &raster))) return Fail(L"CreateRasterizerState", hr);
			rd.ScissorEnable = TRUE;
			if (FAILED(hr = device->CreateRasterizerState(&rd, &rasterScissor)))
				return Fail(L"CreateRasterizerState(Scissor)", hr);

			D3D11_TEXTURE2D_DESC td = {};
			td.Width = td.Height = kTile;
			td.MipLevels = 1;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_STAGING;
			td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			td.ArraySize = 1;
			td.Format = kAddFormat;
			if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &stagingAdd2D))) return Fail(L"CreateTexture2D(staging)", hr);
			td.Format = kRetainFormat;
			if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &stagingRetain2D))) return Fail(L"CreateTexture2D(staging)", hr);
			td.ArraySize = kSlices;
			td.Format = kAddFormat;
			if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &stagingAddArray))) return Fail(L"CreateTexture2D(staging array)", hr);
			td.Format = kRetainFormat;
			if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &stagingRetainArray))) return Fail(L"CreateTexture2D(staging array)", hr);
			return true;
		}

		// 与 CreateOperatorPage + EnsureItemPool 相同的资源与视图。
		bool CreatePool(Pool& pool)
		{
			D3D11_TEXTURE2D_DESC td = {};
			td.Width = td.Height = kTile;
			td.MipLevels = 1;
			td.ArraySize = kSlices;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			auto create = [&](DXGI_FORMAT format, ComPtr<ID3D11Texture2D>& texture,
				std::vector<ComPtr<ID3D11RenderTargetView>>& rtvs,
				std::vector<ComPtr<ID3D11ShaderResourceView>>& srvs, ComPtr<ID3D11RenderTargetView>& all)
			{
				td.Format = format;
				HRESULT hr = device->CreateTexture2D(&td, nullptr, &texture);
				if (FAILED(hr)) return Fail(L"CreateTexture2D(pool)", hr);
				rtvs.resize(kSlices);
				srvs.resize(kSlices);
				for (UINT slice = 0; slice < kSlices; ++slice)
				{
					D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
					sv.Format = format;
					sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
					sv.Texture2DArray.MipLevels = 1;
					sv.Texture2DArray.FirstArraySlice = slice;
					sv.Texture2DArray.ArraySize = 1;
					if (FAILED(hr = device->CreateShaderResourceView(texture.Get(), &sv, &srvs[slice])))
						return Fail(L"CreateShaderResourceView(slice)", hr);
					D3D11_RENDER_TARGET_VIEW_DESC rv = {};
					rv.Format = format;
					rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
					rv.Texture2DArray.FirstArraySlice = slice;
					rv.Texture2DArray.ArraySize = 1;
					if (FAILED(hr = device->CreateRenderTargetView(texture.Get(), &rv, &rtvs[slice])))
						return Fail(L"CreateRenderTargetView(slice)", hr);
				}
				D3D11_RENDER_TARGET_VIEW_DESC rv = {};
				rv.Format = format;
				rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
				rv.Texture2DArray.FirstArraySlice = 0;
				rv.Texture2DArray.ArraySize = kSlices;
				if (FAILED(hr = device->CreateRenderTargetView(texture.Get(), &rv, &all)))
					return Fail(L"CreateRenderTargetView(all slices)", hr);
				return true;
			};
			return create(kAddFormat, pool.add, pool.addRTV, pool.addSRV, pool.addAll) &&
				create(kRetainFormat, pool.retain, pool.retainRTV, pool.retainSRV, pool.retainAll);
		}

		bool CreateTarget(Target& target)
		{
			D3D11_TEXTURE2D_DESC td = {};
			td.Width = td.Height = kTile;
			td.MipLevels = 1;
			td.ArraySize = 1;
			td.SampleDesc.Count = 1;
			td.Usage = D3D11_USAGE_DEFAULT;
			td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			td.Format = kAddFormat;
			HRESULT hr = device->CreateTexture2D(&td, nullptr, &target.add);
			if (FAILED(hr)) return Fail(L"CreateTexture2D(target)", hr);
			td.Format = kRetainFormat;
			if (FAILED(hr = device->CreateTexture2D(&td, nullptr, &target.retain))) return Fail(L"CreateTexture2D(target)", hr);
			if (FAILED(hr = device->CreateRenderTargetView(target.add.Get(), nullptr, &target.addRTV)))
				return Fail(L"CreateRenderTargetView(target)", hr);
			if (FAILED(hr = device->CreateRenderTargetView(target.retain.Get(), nullptr, &target.retainRTV)))
				return Fail(L"CreateRenderTargetView(target)", hr);
			return true;
		}

		void Unbind()
		{
			ID3D11ShaderResourceView* nulls[4] = {};
			context->PSSetShaderResources(0, 4, nulls);
		}

		void BindTargets(ID3D11RenderTargetView* add, ID3D11RenderTargetView* retain)
		{
			Unbind();
			ID3D11RenderTargetView* targets[] = { add, retain };
			context->OMSetRenderTargets(2, targets, nullptr);
			D3D11_VIEWPORT viewport = { 0, 0, static_cast<float>(kTile), static_cast<float>(kTile), 0, 1 };
			context->RSSetViewports(1, &viewport);
		}

		bool SetFill(const float color[4], float retainValue)
		{
			D3D11_MAPPED_SUBRESOURCE mapped = {};
			const HRESULT hr = context->Map(constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
			if (FAILED(hr)) return Fail(L"Map(CB)", hr);
			float data[8] = { color[0], color[1], color[2], color[3], retainValue, 0, 0, 0 };
			memcpy(mapped.pData, data, sizeof(data));
			context->Unmap(constants.Get(), 0);
			return true;
		}

		void Draw(ID3D11PixelShader* ps, const RECT* scissor)
		{
			context->IASetInputLayout(nullptr);
			context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			context->VSSetShader(vs.Get(), nullptr, 0);
			context->PSSetShader(ps, nullptr, 0);
			ID3D11Buffer* buffers[] = { constants.Get() };
			context->PSSetConstantBuffers(0, 1, buffers);
			ID3D11SamplerState* samplers[] = { sampler.Get() };
			context->PSSetSamplers(0, 1, samplers);
			context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
			if (scissor)
			{
				const D3D11_RECT rect = { scissor->left, scissor->top, scissor->right, scissor->bottom };
				context->RSSetScissorRects(1, &rect);
				context->RSSetState(rasterScissor.Get());
			}
			else context->RSSetState(raster.Get());
			context->Draw(3, 0);
		}

		bool FillRect(ID3D11RenderTargetView* add, ID3D11RenderTargetView* retain,
			const float color[4], float retainValue, const RECT* rect)
		{
			if (!SetFill(color, retainValue)) return false;
			BindTargets(add, retain);
			Draw(psFill.Get(), rect);
			return true;
		}

		// 与 Draw3 ClearItemPool 相同：解绑后用多切片 RTV 各清一次。
		void ClearAllSlices(Pool& pool)
		{
			Unbind();
			context->OMSetRenderTargets(0, nullptr, nullptr);
			const float addClear[4] = {};
			const float retainClear[4] = { 1, 1, 1, 1 };
			if (g_simulateBrokenClear)
			{
				// 自检用：模拟"只清第 0 片"的驱动行为，验证探针能报告失败。
				context->ClearRenderTargetView(pool.addRTV[0].Get(), addClear);
				context->ClearRenderTargetView(pool.retainRTV[0].Get(), retainClear);
				return;
			}
			context->ClearRenderTargetView(pool.addAll.Get(), addClear);
			context->ClearRenderTargetView(pool.retainAll.Get(), retainClear);
		}

		// 与 Draw3 ClearOperator 相同：逐片绑定单切片 RTV 后清除。
		void ClearEachSlice(Pool& pool, UINT count)
		{
			const float addClear[4] = {};
			const float retainClear[4] = { 1, 1, 1, 1 };
			for (UINT slice = 0; slice < count; ++slice)
			{
				BindTargets(pool.addRTV[slice].Get(), pool.retainRTV[slice].Get());
				context->ClearRenderTargetView(pool.addRTV[slice].Get(), addClear);
				context->ClearRenderTargetView(pool.retainRTV[slice].Get(), retainClear);
			}
		}

		bool CheckMapped(ID3D11Texture2D* stagingAdd, ID3D11Texture2D* stagingRetain, UINT subresource,
			const Expectation& expect, int byteTolerance, float retainTolerance, CheckResult& result)
		{
			D3D11_MAPPED_SUBRESOURCE add = {}, retain = {};
			HRESULT hr = context->Map(stagingAdd, subresource, D3D11_MAP_READ, 0, &add);
			if (FAILED(hr)) return Fail(L"Map(staging add)", hr);
			hr = context->Map(stagingRetain, subresource, D3D11_MAP_READ, 0, &retain);
			if (FAILED(hr))
			{
				context->Unmap(stagingAdd, subresource);
				return Fail(L"Map(staging retain)", hr);
			}
			for (UINT y = 0; y < kTile; ++y)
			{
				const auto* addRow = static_cast<const uint8_t*>(add.pData) + static_cast<size_t>(y) * add.RowPitch;
				const auto* retainRow = reinterpret_cast<const uint16_t*>(
					static_cast<const uint8_t*>(retain.pData) + static_cast<size_t>(y) * retain.RowPitch);
				for (UINT x = 0; x < kTile; ++x)
				{
					// B8G8R8A8 内存顺序为 B,G,R,A。
					Pixel got;
					got.b = addRow[x * 4 + 0];
					got.g = addRow[x * 4 + 1];
					got.r = addRow[x * 4 + 2];
					got.a = addRow[x * 4 + 3];
					got.retain = DirectX::PackedVector::XMConvertHalfToFloat(retainRow[x]);
					const Pixel want = expect(x, y);
					++result.total;
					const bool ok = std::abs(got.r - want.r) <= byteTolerance &&
						std::abs(got.g - want.g) <= byteTolerance &&
						std::abs(got.b - want.b) <= byteTolerance &&
						std::abs(got.a - want.a) <= byteTolerance &&
						std::abs(got.retain - want.retain) <= retainTolerance;
					if (!ok)
					{
						if (result.mismatches++ == 0)
						{
							result.firstX = x;
							result.firstY = y;
							result.got = got;
							result.expected = want;
						}
					}
				}
			}
			context->Unmap(stagingRetain, subresource);
			context->Unmap(stagingAdd, subresource);
			return true;
		}

		// 复制读回：CopyResource 整个数组到暂存纹理后逐片 Map。
		bool ReadPoolByCopy(Pool& pool, UINT slice, const Expectation& expect, CheckResult& result)
		{
			if (slice == 0)
			{
				Unbind();
				context->OMSetRenderTargets(0, nullptr, nullptr);
				context->CopyResource(stagingAddArray.Get(), pool.add.Get());
				context->CopyResource(stagingRetainArray.Get(), pool.retain.Get());
			}
			return CheckMapped(stagingAddArray.Get(), stagingRetainArray.Get(),
				D3D11CalcSubresource(0, slice, 1), expect, 0, 1e-3f, result);
		}

		// 采样读回：与 Draw3 type 15 相同，绑定单切片 SRV、采样视图内第 0 层。
		bool ReadPoolBySample(Pool& pool, UINT slice, Target& scratch, const Expectation& expect, CheckResult& result)
		{
			BindTargets(scratch.addRTV.Get(), scratch.retainRTV.Get());
			ID3D11ShaderResourceView* sources[] = { pool.addSRV[slice].Get(), pool.retainSRV[slice].Get() };
			context->PSSetShaderResources(0, 2, sources);
			Draw(psCopy.Get(), nullptr);
			Unbind();
			return ReadTarget(scratch, expect, 0, 1e-3f, result);
		}

		bool ReadTarget(Target& target, const Expectation& expect, int byteTolerance, float retainTolerance,
			CheckResult& result)
		{
			context->OMSetRenderTargets(0, nullptr, nullptr);
			context->CopyResource(stagingAdd2D.Get(), target.add.Get());
			context->CopyResource(stagingRetain2D.Get(), target.retain.Get());
			return CheckMapped(stagingAdd2D.Get(), stagingRetain2D.Get(), 0, expect, byteTolerance, retainTolerance, result);
		}

		bool DeviceAlive()
		{
			const HRESULT reason = device->GetDeviceRemovedReason();
			if (FAILED(reason)) return Fail(L"设备已移除（GetDeviceRemovedReason）", reason);
			return true;
		}
	};

	// 每片不同的非零填充值：模拟暂存池在上一次使用后留下的内容。
	Pixel SliceFill(UINT slice)
	{
		Pixel pixel;
		pixel.r = 10 + 7 * static_cast<int>(slice);
		pixel.g = 200 - 5 * static_cast<int>(slice);
		pixel.b = 1 + 3 * static_cast<int>(slice);
		pixel.a = 128 + static_cast<int>(slice);
		pixel.retain = 0.25f + static_cast<float>(slice) / 128.0f; // FP16 可精确表示
		return pixel;
	}

	void ToColor(const Pixel& pixel, float color[4])
	{
		color[0] = pixel.r / 255.0f;
		color[1] = pixel.g / 255.0f;
		color[2] = pixel.b / 255.0f;
		color[3] = pixel.a / 255.0f;
	}

	const Pixel kIdentity = { 0, 0, 0, 0, 1.0f };

	struct TestOutcome
	{
		std::wstring id;
		std::wstring title;
		bool passed = true;
		bool aborted = false;
		std::vector<std::wstring> details;
	};

	void AddMismatch(TestOutcome& outcome, const std::wstring& where, const CheckResult& check)
	{
		if (!check.mismatches) return;
		outcome.passed = false;
		if (outcome.details.size() >= 12) return;
		outcome.details.push_back(Format(
			L"%s：%zu/%zu 像素不符；首个 (%u,%u) 读到 RGBA=(%d,%d,%d,%d) Retain=%.4f，期望 RGBA=(%d,%d,%d,%d) Retain=%.4f",
			where.c_str(), check.mismatches, check.total, check.firstX, check.firstY,
			check.got.r, check.got.g, check.got.b, check.got.a, check.got.retain,
			check.expected.r, check.expected.g, check.expected.b, check.expected.a, check.expected.retain));
	}

	bool FillAllByClear(Probe& probe, Pool& pool)
	{
		for (UINT slice = 0; slice < kSlices; ++slice)
		{
			float color[4];
			const Pixel fill = SliceFill(slice);
			ToColor(fill, color);
			const float retain[4] = { fill.retain, fill.retain, fill.retain, fill.retain };
			probe.BindTargets(pool.addRTV[slice].Get(), pool.retainRTV[slice].Get());
			probe.context->ClearRenderTargetView(pool.addRTV[slice].Get(), color);
			probe.context->ClearRenderTargetView(pool.retainRTV[slice].Get(), retain);
		}
		return true;
	}

	bool FillAllByDraw(Probe& probe, Pool& pool)
	{
		for (UINT slice = 0; slice < kSlices; ++slice)
		{
			float color[4];
			const Pixel fill = SliceFill(slice);
			ToColor(fill, color);
			if (!probe.FillRect(pool.addRTV[slice].Get(), pool.retainRTV[slice].Get(), color, fill.retain, nullptr))
				return false;
		}
		return true;
	}

	enum class ReadMode { Copy, Sample, Both };

	bool CheckPool(Probe& probe, Pool& pool, ReadMode mode, const std::function<Pixel(UINT)>& perSlice,
		TestOutcome& outcome)
	{
		Target scratch;
		if (mode != ReadMode::Copy && !probe.CreateTarget(scratch)) return false;
		if (mode != ReadMode::Sample)
		{
			for (UINT slice = 0; slice < kSlices; ++slice)
			{
				const Pixel want = perSlice(slice);
				CheckResult check;
				if (!probe.ReadPoolByCopy(pool, slice, [&](UINT, UINT) { return want; }, check)) return false;
				AddMismatch(outcome, Format(L"复制读回 切片 %u", slice), check);
			}
		}
		if (mode != ReadMode::Copy)
		{
			for (UINT slice = 0; slice < kSlices; ++slice)
			{
				const Pixel want = perSlice(slice);
				CheckResult check;
				if (!probe.ReadPoolBySample(pool, slice, scratch, [&](UINT, UINT) { return want; }, check)) return false;
				AddMismatch(outcome, Format(L"采样读回 切片 %u", slice), check);
			}
		}
		return true;
	}

	bool Inside(const RECT& rect, UINT x, UINT y)
	{
		return static_cast<LONG>(x) >= rect.left && static_cast<LONG>(x) < rect.right &&
			static_cast<LONG>(y) >= rect.top && static_cast<LONG>(y) < rect.bottom;
	}

	// 暂存池生产形态：多轮"整组（或逐片）清除 → 项 A 画入切片 0、项 B 画入切片 1 → 同时绑定两个单切片 SRV 合成"。
	// 各轮之间不读回，最后统一读回，避免读回同步掩盖排序问题。残留表现为本轮矩形之外出现旧内容。
	bool RunProductionRounds(Probe& probe, bool clearEachSlice, TestOutcome& outcome)
	{
		Pool pool;
		if (!probe.CreatePool(pool) || !FillAllByDraw(probe, pool)) return false;
		std::vector<Target> outputs(kRounds);
		for (Target& target : outputs)
			if (!probe.CreateTarget(target)) return false;

		const Pixel colorA = { 204, 26, 26, 204, 0.2f };
		const Pixel colorB = { 26, 26, 204, 204, 0.2f };
		std::vector<RECT> rectsA(kRounds), rectsB(kRounds);
		for (UINT round = 0; round < kRounds; ++round)
		{
			rectsA[round] = { static_cast<LONG>(16 + 12 * round), static_cast<LONG>(16 + 8 * round),
				static_cast<LONG>(96 + 12 * round), static_cast<LONG>(120 + 8 * round) };
			rectsB[round] = { static_cast<LONG>(100 + 12 * round), static_cast<LONG>(60 + 14 * round),
				static_cast<LONG>(150 + 12 * round), static_cast<LONG>(110 + 14 * round) };
			if (clearEachSlice) probe.ClearEachSlice(pool, 2);
			else probe.ClearAllSlices(pool);
			float color[4];
			ToColor(colorA, color);
			if (!probe.FillRect(pool.addRTV[0].Get(), pool.retainRTV[0].Get(), color, colorA.retain, &rectsA[round]))
				return false;
			ToColor(colorB, color);
			if (!probe.FillRect(pool.addRTV[1].Get(), pool.retainRTV[1].Get(), color, colorB.retain, &rectsB[round]))
				return false;
			probe.BindTargets(outputs[round].addRTV.Get(), outputs[round].retainRTV.Get());
			ID3D11ShaderResourceView* sources[] = {
				pool.addSRV[0].Get(), pool.retainSRV[0].Get(), pool.addSRV[1].Get(), pool.retainSRV[1].Get() };
			probe.context->PSSetShaderResources(0, 4, sources);
			probe.Draw(probe.psCompose.Get(), nullptr);
			probe.Unbind();
		}

		// 期望值按量化后的输入计算：Add = Al + Rl*Ae，Retain = Rl*Re。
		auto quantize = [](float value) { return static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
		for (UINT round = 0; round < kRounds; ++round)
		{
			const RECT a = rectsA[round], b = rectsB[round];
			auto expected = [&](UINT x, UINT y)
			{
				const Pixel earlier = Inside(a, x, y) ? colorA : kIdentity;
				const Pixel later = Inside(b, x, y) ? colorB : kIdentity;
				const float lr = later.retain;
				Pixel out;
				out.r = quantize(later.r / 255.0f + lr * earlier.r / 255.0f);
				out.g = quantize(later.g / 255.0f + lr * earlier.g / 255.0f);
				out.b = quantize(later.b / 255.0f + lr * earlier.b / 255.0f);
				out.a = quantize(later.a / 255.0f + lr * earlier.a / 255.0f);
				out.retain = lr * earlier.retain;
				return out;
			};
			CheckResult check;
			if (!probe.ReadTarget(outputs[round], expected, 2, 2e-3f, check)) return false;
			// 区分残留：统计本轮两矩形之外的不符像素。
			CheckResult outsideOnly;
			if (!probe.ReadTarget(outputs[round], [&](UINT x, UINT y)
				{
					if (Inside(a, x, y) || Inside(b, x, y)) return expected(x, y);
					return kIdentity;
				}, 2, 2e-3f, outsideOnly)) return false;
			if (check.mismatches)
			{
				AddMismatch(outcome, Format(L"第 %u 轮合成结果", round + 1), check);
				outcome.details.push_back(Format(L"  其中本轮矩形之外（残留）不符 %zu 像素", outsideOnly.mismatches));
			}
		}
		return true;
	}

	using TestFunction = std::function<bool(Probe&, TestOutcome&)>;

	struct TestCase
	{
		const wchar_t* id;
		const wchar_t* title;
		TestFunction run;
	};

	std::vector<TestCase> BuildTests()
	{
		std::vector<TestCase> tests;
		tests.push_back({ L"A1", L"[对照] 逐片 RTV 清除写入后，复制读回", [](Probe& probe, TestOutcome& outcome)
		{
			Pool pool;
			return probe.CreatePool(pool) && FillAllByClear(probe, pool) &&
				CheckPool(probe, pool, ReadMode::Copy, SliceFill, outcome);
		} });
		tests.push_back({ L"A2", L"[对照] 逐片绘制写入后，单切片 SRV 采样读回（含非零切片）", [](Probe& probe, TestOutcome& outcome)
		{
			Pool pool;
			return probe.CreatePool(pool) && FillAllByDraw(probe, pool) &&
				CheckPool(probe, pool, ReadMode::Both, SliceFill, outcome);
		} });
		tests.push_back({ L"B0", L"[关键] 新建纹理直接用多切片 RTV 整组清除，复制读回", [](Probe& probe, TestOutcome& outcome)
		{
			Pool pool;
			if (!probe.CreatePool(pool)) return false;
			probe.ClearAllSlices(pool);
			return CheckPool(probe, pool, ReadMode::Copy, [](UINT) { return kIdentity; }, outcome);
		} });
		tests.push_back({ L"B1", L"[关键] 逐片清除写入非零值 → 多切片 RTV 整组清除，复制读回", [](Probe& probe, TestOutcome& outcome)
		{
			Pool pool;
			if (!probe.CreatePool(pool) || !FillAllByClear(probe, pool)) return false;
			probe.ClearAllSlices(pool);
			return CheckPool(probe, pool, ReadMode::Copy, [](UINT) { return kIdentity; }, outcome);
		} });
		tests.push_back({ L"B2", L"[关键] 逐片绘制写入非零值 → 多切片 RTV 整组清除，复制与采样读回", [](Probe& probe, TestOutcome& outcome)
		{
			Pool pool;
			if (!probe.CreatePool(pool) || !FillAllByDraw(probe, pool)) return false;
			probe.ClearAllSlices(pool);
			return CheckPool(probe, pool, ReadMode::Both, [](UINT) { return kIdentity; }, outcome);
		} });
		tests.push_back({ L"C1", L"[修复形态] 逐片绘制写入非零值 → 逐片单切片 RTV 清除，复制与采样读回", [](Probe& probe, TestOutcome& outcome)
		{
			Pool pool;
			if (!probe.CreatePool(pool) || !FillAllByDraw(probe, pool)) return false;
			probe.ClearEachSlice(pool, kSlices);
			return CheckPool(probe, pool, ReadMode::Both, [](UINT) { return kIdentity; }, outcome);
		} });
		tests.push_back({ L"D1", L"[关键] 暂存池生产形态 8 轮：整组清除 + 两项画入切片 0/1 + 合成", [](Probe& probe, TestOutcome& outcome)
		{
			return RunProductionRounds(probe, false, outcome);
		} });
		tests.push_back({ L"D2", L"[修复形态] 暂存池生产形态 8 轮：逐片清除切片 0/1 + 合成", [](Probe& probe, TestOutcome& outcome)
		{
			return RunProductionRounds(probe, true, outcome);
		} });
		return tests;
	}

	std::wstring FeatureLevelName(D3D_FEATURE_LEVEL level)
	{
		switch (level)
		{
		case D3D_FEATURE_LEVEL_11_1: return L"11_1";
		case D3D_FEATURE_LEVEL_11_0: return L"11_0";
		case D3D_FEATURE_LEVEL_10_1: return L"10_1";
		case D3D_FEATURE_LEVEL_10_0: return L"10_0";
		default: return Format(L"0x%X", static_cast<unsigned>(level));
		}
	}

	void DescribeAdapter(IDXGIAdapter1* adapter)
	{
		DXGI_ADAPTER_DESC1 desc = {};
		if (FAILED(adapter->GetDesc1(&desc)))
		{
			Line(L"  适配器信息读取失败");
			return;
		}
		Line(L"  适配器：%s", desc.Description);
		Line(L"  VendorId=0x%04X DeviceId=0x%04X SubSysId=0x%08X Revision=0x%X Flags=0x%X",
			desc.VendorId, desc.DeviceId, desc.SubSysId, desc.Revision, desc.Flags);
		Line(L"  专用显存=%llu MiB 共享内存=%llu MiB",
			static_cast<unsigned long long>(desc.DedicatedVideoMemory >> 20),
			static_cast<unsigned long long>(desc.SharedSystemMemory >> 20));
		LARGE_INTEGER umd = {};
		if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
			Line(L"  UMD 驱动版本=%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart),
				HIWORD(umd.LowPart), LOWORD(umd.LowPart));
	}

	// 返回：0 全部通过，1 有失败，2 设备无法运行。
	int RunDevice(const wchar_t* label, IDXGIAdapter1* adapter, D3D_DRIVER_TYPE driver)
	{
		Line(L"");
		Line(L"==== %s ====", label);
		Probe probe;
		D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
			D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
		D3D_FEATURE_LEVEL level = {};
		const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
		HRESULT hr = D3D11CreateDevice(adapter, driver, nullptr, flags, levels, ARRAYSIZE(levels),
			D3D11_SDK_VERSION, &probe.device, &level, &probe.context);
		if (hr == E_INVALIDARG)
			hr = D3D11CreateDevice(adapter, driver, nullptr, flags, levels + 1, ARRAYSIZE(levels) - 1,
				D3D11_SDK_VERSION, &probe.device, &level, &probe.context);
		if (FAILED(hr))
		{
			Line(L"  D3D11CreateDevice 失败（HRESULT 0x%08X），跳过该设备", static_cast<unsigned>(hr));
			return 2;
		}
		ComPtr<IDXGIDevice> dxgiDevice;
		ComPtr<IDXGIAdapter> baseAdapter;
		ComPtr<IDXGIAdapter1> actual;
		if (SUCCEEDED(probe.device.As(&dxgiDevice)) && SUCCEEDED(dxgiDevice->GetAdapter(&baseAdapter)) &&
			SUCCEEDED(baseAdapter.As(&actual)))
			DescribeAdapter(actual.Get());
		Line(L"  驱动类型=%s 特性级别=%s", driver == D3D_DRIVER_TYPE_WARP ? L"WARP" : L"HARDWARE",
			FeatureLevelName(level).c_str());
		D3D11_FEATURE_DATA_D3D11_OPTIONS options = {};
		if (SUCCEEDED(probe.device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options))))
			Line(L"  ClearView=%d MapNoOverwriteOnDynamicBufferSRV=%d", options.ClearView,
				options.MapNoOverwriteOnDynamicBufferSRV);
		if (!probe.Init())
		{
			Line(L"  初始化失败：%s", probe.failure.c_str());
			return 2;
		}

		int status = 0;
		for (const TestCase& test : BuildTests())
		{
			TestOutcome outcome;
			outcome.id = test.id;
			outcome.title = test.title;
			probe.failure.clear();
			bool completed = false;
			try { completed = test.run(probe, outcome) && probe.DeviceAlive(); }
			catch (...) { probe.failure = L"异常"; }
			if (!completed)
			{
				Line(L"  [中止] %s %s：%s", test.id, test.title, probe.failure.c_str());
				status = 2;
				if (FAILED(probe.device->GetDeviceRemovedReason())) break;
				continue;
			}
			Line(L"  [%s] %s %s", outcome.passed ? L"通过" : L"失败", test.id, test.title);
			for (const std::wstring& detail : outcome.details) Line(L"         %s", detail.c_str());
			if (!outcome.passed && status == 0) status = 1;
		}
		return status;
	}

	std::wstring ExeDirectory()
	{
		wchar_t path[MAX_PATH] = {};
		const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
		std::wstring result(path, length);
		const size_t slash = result.find_last_of(L"\\/");
		return slash == std::wstring::npos ? L"." : result.substr(0, slash);
	}

	bool WriteReport(const std::wstring& path)
	{
		const int bytes = WideCharToMultiByte(CP_UTF8, 0, g_report.c_str(), static_cast<int>(g_report.size()),
			nullptr, 0, nullptr, nullptr);
		std::string utf8(static_cast<size_t>(bytes), '\0');
		WideCharToMultiByte(CP_UTF8, 0, g_report.c_str(), static_cast<int>(g_report.size()),
			utf8.data(), bytes, nullptr, nullptr);
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) return false;
		DWORD written = 0;
		const unsigned char bom[] = { 0xEF, 0xBB, 0xBF }; // 带 BOM，旧版记事本也能正确显示中文
		bool ok = WriteFile(file, bom, sizeof(bom), &written, nullptr) &&
			WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
		CloseHandle(file);
		return ok;
	}

	std::wstring OsVersion()
	{
		using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
		OSVERSIONINFOW info = { sizeof(info) };
		const auto fn = reinterpret_cast<RtlGetVersionFn>(
			GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
		if (!fn || fn(&info) != 0) return L"未知";
		return Format(L"%lu.%lu.%lu", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
	}
}

int wmain(int argc, wchar_t** argv)
{
	bool pause = true;
	for (int i = 1; i < argc; ++i)
	{
		const std::wstring arg = argv[i];
		if (arg == L"--simulate-broken-clear") g_simulateBrokenClear = true;
		else if (arg == L"--no-pause") pause = false;
	}

	SYSTEMTIME now = {};
	GetLocalTime(&now);
	Line(L"Inkeys 兆芯暂存池探针 v%s", kProbeVersion);
	Line(L"时间：%04u-%02u-%02u %02u:%02u:%02u  系统：%s", now.wYear, now.wMonth, now.wDay,
		now.wHour, now.wMinute, now.wSecond, OsVersion().c_str());
	if (g_simulateBrokenClear)
		Line(L"注意：已启用 --simulate-broken-clear（自检模式，整组清除被替换为只清第 0 片，B/D1 应失败）");

	int overall = 0;
	auto merge = [&](int status) { overall = (std::max)(overall, status); };

	ComPtr<IDXGIFactory1> factory;
	if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
	{
		ComPtr<IDXGIAdapter1> adapter;
		for (UINT index = 0; factory->EnumAdapters1(index, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++index)
		{
			DXGI_ADAPTER_DESC1 desc = {};
			if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
			merge(RunDevice(Format(L"硬件适配器 #%u", index).c_str(), adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN));
		}
	}
	else Line(L"CreateDXGIFactory1 失败，跳过硬件适配器");
	merge(RunDevice(L"WARP（软件对照）", nullptr, D3D_DRIVER_TYPE_WARP));

	Line(L"");
	Line(L"==== 判读 ====");
	Line(L"若兆芯硬件上 B0/B1/B2/D1 失败、C1/D2 通过，而 WARP 全部通过：");
	Line(L"  说明多切片 RTV 整组清除没有清掉非零切片，与形状纠正杂块的首要假设一致。");
	Line(L"若 A1/A2 失败：单切片 RTV 写入或单切片 SRV 采样本身有问题。");
	Line(L"若全部通过：暂存池清除不是原因，需要回到其他假设。");
	Line(L"总体结果：%s", overall == 0 ? L"全部通过" : overall == 1 ? L"存在失败项" : L"存在中止项");

	const std::wstring name = Format(L"zhaoxin-probe-report-%04u%02u%02u-%02u%02u%02u.txt",
		now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
	std::wstring path = ExeDirectory() + L"\\" + name;
	if (!WriteReport(path))
	{
		wchar_t temp[MAX_PATH] = {};
		GetTempPathW(MAX_PATH, temp);
		path = std::wstring(temp) + name;
		if (!WriteReport(path)) path.clear();
	}
	Out(path.empty() ? L"\r\n报告写入失败。\r\n" : L"\r\n报告已保存：" + path + L"\r\n");

	// 双击运行时控制台只属于本进程，等待回车再关闭窗口。
	DWORD processes[2] = {};
	if (pause && GetConsoleProcessList(processes, 2) == 1)
	{
		Out(L"按回车键退出……");
		HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
		FlushConsoleInputBuffer(input);
		wchar_t buffer[8];
		DWORD read = 0;
		ReadConsoleW(input, buffer, 1, &read, nullptr);
	}
	return overall;
}
