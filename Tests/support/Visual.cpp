#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Visual.h"
#include "Artifacts.h"
#include "Events.h"
#include "Record.h"

#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
	using Microsoft::WRL::ComPtr;

	struct Image
	{
		unsigned width = 0, height = 0;
		std::vector<std::uint8_t> bytes;
	};

	struct ComScope
	{
		HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		~ComScope() { if (SUCCEEDED(result)) CoUninitialize(); }
	};

	ComPtr<IWICImagingFactory> Factory()
	{
		ComPtr<IWICImagingFactory> factory;
		(void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
		return factory;
	}

	bool Load(const std::filesystem::path& path, Image& image)
	{
		const auto factory = Factory();
		ComPtr<IWICBitmapDecoder> decoder;
		ComPtr<IWICBitmapFrameDecode> frame;
		ComPtr<IWICFormatConverter> converter;
		if (!factory || FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder))
			|| FAILED(decoder->GetFrame(0, &frame)) || FAILED(factory->CreateFormatConverter(&converter))
			|| FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))
			|| FAILED(converter->GetSize(&image.width, &image.height))) return false;
		image.bytes.resize(static_cast<std::size_t>(image.width) * image.height * 4);
		return SUCCEEDED(converter->CopyPixels(nullptr, image.width * 4, static_cast<UINT>(image.bytes.size()), image.bytes.data()));
	}

	bool Save(const std::filesystem::path& path, const Image& image)
	{
		const auto factory = Factory();
		ComPtr<IWICStream> stream;
		ComPtr<IWICBitmapEncoder> encoder;
		ComPtr<IWICBitmapFrameEncode> frame;
		ComPtr<IWICBitmap> bitmap;
		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		auto bytes = image.bytes;
		return factory && SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))
			&& SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
			&& SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
			&& SUCCEEDED(frame->Initialize(nullptr))
			&& SUCCEEDED(factory->CreateBitmapFromMemory(image.width, image.height, GUID_WICPixelFormat32bppPBGRA, image.width * 4,
				static_cast<UINT>(bytes.size()), bytes.data(), &bitmap))
			&& SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
	}

	// 从产物目录向上找到仓库里的基准图目录。
	std::filesystem::path BaselineDirectory()
	{
		for (auto root = Inkeys::Testing::ArtifactDirectory(); root != root.parent_path(); root = root.parent_path())
			if (std::filesystem::exists(root / L"Tests" / L"visual")) return root / L"Tests" / L"visual";
		wchar_t module[1024]{};
		(void)GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
		for (auto root = std::filesystem::path(module).parent_path(); root != root.parent_path(); root = root.parent_path())
			if (std::filesystem::exists(root / L"Tests" / L"visual")) return root / L"Tests" / L"visual";
		return {};
	}

	bool Match(std::string_view name, const Image& actual, Inkeys::Testing::VisualOptions options, std::source_location where)
	{
		using namespace Inkeys::Testing;
		const std::filesystem::path relative = std::u8string(reinterpret_cast<const char8_t*>(name.data()), name.size());
		auto file = relative;
		file += L".png";
		const auto baseline = BaselineDirectory() / file;
		const auto output = ArtifactDirectory() / L"visual" / relative;
		VisualReport report;
		report.name = name;
		report.major = options.importance == Importance::Major;
		report.actual = output / L"actual.png";
		if (!Record(Save(report.actual, actual), "write actual image " + std::string(name), where)) return false;
		Image expected;
		if (!std::filesystem::exists(baseline))
		{
			// 首次建立同样要批准，不能让 agent 自己把当前画面定为正确。
			ReportVisual(report);
			return true;
		}
		if (!Record(Load(baseline, expected), "read baseline image " + std::string(name), where)) return false;
		report.expected = output / L"expected.png";
		if (expected.width != actual.width || expected.height != actual.height)
		{
			(void)Save(report.expected, expected);
			report.different = -1;
			ReportVisual(report);
			return Record(false, "画面「" + std::string(name) + "」尺寸不同：基准 " + std::to_string(expected.width) + "×" + std::to_string(expected.height)
				+ "，实际 " + std::to_string(actual.width) + "×" + std::to_string(actual.height), where);
		}
		// 差异图：相同处压暗显示基准，不同处用纯红标出，一眼能看到位置。
		Image difference{ actual.width, actual.height, std::vector<std::uint8_t>(actual.bytes.size()) };
		unsigned left = actual.width, top = actual.height, right = 0, bottom = 0;
		int count = 0, peak = 0;
		for (unsigned y = 0; y < actual.height; ++y)
			for (unsigned x = 0; x < actual.width; ++x)
			{
				const auto at = (static_cast<std::size_t>(y) * actual.width + x) * 4;
				int delta = 0;
				for (int channel = 0; channel < 4; ++channel)
					delta = (std::max)(delta, std::abs(static_cast<int>(actual.bytes[at + channel]) - expected.bytes[at + channel]));
				const bool changed = delta > options.tolerance;
				for (int channel = 0; channel < 3; ++channel)
					difference.bytes[at + channel] = changed ? (channel == 2 ? 255 : 0) : static_cast<std::uint8_t>(expected.bytes[at + channel] / 4);
				difference.bytes[at + 3] = 255;
				if (!changed) continue;
				++count;
				peak = (std::max)(peak, delta);
				left = (std::min)(left, x); right = (std::max)(right, x + 1);
				top = (std::min)(top, y); bottom = (std::max)(bottom, y + 1);
			}
		if (count <= options.allowedPixels) return Record(true, "image matches baseline", where);
		report.different = count;
		report.difference = output / L"diff.png";
		(void)Save(report.expected, expected);
		(void)Save(report.difference, difference);
		ReportVisual(report);
		return Record(false, "画面「" + std::string(name) + "」与基准不同：" + std::to_string(count) + " 个像素，最大差值 " + std::to_string(peak)
			+ "，区域 (" + std::to_string(left) + "," + std::to_string(top) + ")-(" + std::to_string(right) + "," + std::to_string(bottom) + ")", where);
	}
}

namespace Inkeys::Testing
{
	bool MatchImage(std::string_view name, unsigned width, unsigned height, std::span<const std::uint8_t> bgra,
		VisualOptions options, std::source_location where)
	{
		if (!Record(width && height && bgra.size() == static_cast<std::size_t>(width) * height * 4, "image buffer matches its size", where)) return false;
		const ComScope com;
		return Match(name, { width, height, { bgra.begin(), bgra.end() } }, options, where);
	}

	bool MatchImageFile(std::string_view name, const std::filesystem::path& png, VisualOptions options, std::source_location where)
	{
		const ComScope com;
		Image image;
		if (!Record(Load(png, image), "read rendered image " + std::string(name), where)) return false;
		return Match(name, image, options, where);
	}
}
