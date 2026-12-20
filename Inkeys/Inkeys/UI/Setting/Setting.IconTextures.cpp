#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <lunasvg/lunasvg.h>
#include "../../../additional/stbimage/stb_image.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include "Setting.IconTextures.h"

namespace Inkeys::UI::Setting::IconTextures
{
	namespace
	{
		struct Entry
		{
			const void* source = nullptr; // 图标数据的地址与长度：换了数据（例如重新扫描读到新文件）就重画
			std::size_t size = 0;
			std::optional<std::uint32_t> color;
			int canvas = 0, content = 0;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
		};
		std::map<std::string, Entry> entries;
		ID3D11Device* cachedDevice = nullptr;

		// 按比例放进 pixels × pixels 的方格里。
		void FitSize(double width, double height, int pixels, int& outWidth, int& outHeight)
		{
			const double scale = (std::min)(pixels / width, pixels / height);
			outWidth = std::clamp(static_cast<int>(std::lround(width * scale)), 1, pixels);
			outHeight = std::clamp(static_cast<int>(std::lround(height * scale)), 1, pixels);
		}

		// SVG 里主栏图标的占位色（与 UI3 的 SVG 图元同一约定）换成实际颜色。
		std::string ReplacePlaceholder(std::string svg, std::uint32_t color)
		{
			// 不透明度用整数拼成三位小数：%f 会随进程的区域设置用逗号作小数点，SVG 就解析不了。
			const unsigned alpha = (color >> 24) & 0xFFu;
			const unsigned thousandths = (alpha * 1000u + 127u) / 255u;
			char rgb[48]{};
			std::snprintf(rgb, sizeof(rgb), "rgba(%u,%u,%u,%u.%03u)", (color >> 16) & 0xFFu, (color >> 8) & 0xFFu, color & 0xFFu,
				thousandths / 1000u, thousandths % 1000u);
			const std::string tag = "rgba(10,0,7,0)";
			for (std::size_t position = svg.find(tag); position != std::string::npos; position = svg.find(tag, position + std::strlen(rgb)))
				svg.replace(position, tag.size(), rgb);
			return svg;
		}

		// 输出预乘 BGRA（canvas × canvas），内容按比例放进 content × content 并居中。
		bool RasterizeSvg(const std::string& svg, int canvas, int content, std::vector<std::uint8_t>& bgra)
		{
			const auto document = lunasvg::Document::loadFromData(svg);
			if (!document || !(document->width() > 0.0F) || !(document->height() > 0.0F)) return false;
			int width = 0, height = 0;
			FitSize(document->width(), document->height(), content, width, height);
			const lunasvg::Bitmap bitmap = document->renderToBitmap(width, height);
			if (bitmap.isNull() || bitmap.width() != width || bitmap.height() != height) return false;
			bgra.assign(static_cast<std::size_t>(canvas) * canvas * 4, 0);
			const int left = (canvas - width) / 2, top = (canvas - height) / 2;
			for (int y = 0; y < height; ++y)
				std::copy_n(bitmap.data() + static_cast<std::size_t>(y) * bitmap.stride(), static_cast<std::size_t>(width) * 4,
					bgra.data() + (static_cast<std::size_t>(top + y) * canvas + left) * 4);
			return true;
		}

		// 一维区域平均的权重表：目标的每个像素覆盖源图上 [i·step, (i+1)·step) 这一段，按覆盖长度给相邻源像素加权。
		// 缩小时每个源像素都按覆盖面积计入（细线不会漏掉）；放大时退化为最近邻的块状采样。
		struct BoxWeights { int first = 0; std::vector<float> weights; };
		std::vector<BoxWeights> BuildBoxWeights(int source, int target)
		{
			std::vector<BoxWeights> table(static_cast<std::size_t>(target));
			const double step = static_cast<double>(source) / target;
			for (int index = 0; index < target; ++index)
			{
				const double begin = index * step, end = (index + 1) * step;
				const int first = (std::min)(static_cast<int>(std::floor(begin)), source - 1);
				const int last = (std::min)(static_cast<int>(std::ceil(end)) - 1, source - 1);
				BoxWeights& entry = table[static_cast<std::size_t>(index)];
				entry.first = first;
				for (int pixel = first; pixel <= (std::max)(first, last); ++pixel)
				{
					const double covered = (std::min)(end, pixel + 1.0) - (std::max)(begin, static_cast<double>(pixel));
					entry.weights.push_back(static_cast<float>((std::max)(0.0, covered) / step));
				}
			}
			return table;
		}

		// PNG 先解码成预乘颜色，再按两个方向分别做区域平均缩放。输出预乘 BGRA（canvas × canvas）。
		bool RasterizePng(const std::vector<std::uint8_t>& png, int canvas, int content, std::vector<std::uint8_t>& bgra)
		{
			if (png.empty() || png.size() > static_cast<std::size_t>(INT_MAX)) return false;
			int sourceWidth = 0, sourceHeight = 0, channels = 0;
			stbi_uc* decoded = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &sourceWidth, &sourceHeight, &channels, STBI_rgb_alpha);
			if (!decoded || sourceWidth <= 0 || sourceHeight <= 0)
			{
				if (decoded) stbi_image_free(decoded);
				return false;
			}
			// 调用方给的 PNG 已按主栏图标的规则校验过宽高（MaxBarPngEdge），这里的像素数不会溢出。
			std::vector<float> source(static_cast<std::size_t>(sourceWidth) * sourceHeight * 4);
			for (std::size_t index = 0; index < source.size(); index += 4)
			{
				const float alpha = decoded[index + 3] / 255.0F;
				source[index + 0] = decoded[index + 2] / 255.0F * alpha; // B
				source[index + 1] = decoded[index + 1] / 255.0F * alpha; // G
				source[index + 2] = decoded[index + 0] / 255.0F * alpha; // R
				source[index + 3] = alpha;
			}
			stbi_image_free(decoded);

			int width = 0, height = 0;
			FitSize(sourceWidth, sourceHeight, content, width, height);
			const std::vector<BoxWeights> columns = BuildBoxWeights(sourceWidth, width);
			const std::vector<BoxWeights> rows = BuildBoxWeights(sourceHeight, height);
			// 先横向：每一源行缩成 width 个像素。
			std::vector<float> horizontal(static_cast<std::size_t>(width) * sourceHeight * 4, 0.0F);
			for (int y = 0; y < sourceHeight; ++y)
				for (int x = 0; x < width; ++x)
				{
					const BoxWeights& box = columns[static_cast<std::size_t>(x)];
					float* out = horizontal.data() + (static_cast<std::size_t>(y) * width + x) * 4;
					for (std::size_t tap = 0; tap < box.weights.size(); ++tap)
					{
						const float* in = source.data() + (static_cast<std::size_t>(y) * sourceWidth + box.first + tap) * 4;
						for (int channel = 0; channel < 4; ++channel) out[channel] += in[channel] * box.weights[tap];
					}
				}
			// 再纵向，写进方格中央。
			bgra.assign(static_cast<std::size_t>(canvas) * canvas * 4, 0);
			const int left = (canvas - width) / 2, top = (canvas - height) / 2;
			for (int y = 0; y < height; ++y)
			{
				const BoxWeights& box = rows[static_cast<std::size_t>(y)];
				for (int x = 0; x < width; ++x)
				{
					float sum[4]{};
					for (std::size_t tap = 0; tap < box.weights.size(); ++tap)
					{
						const float* in = horizontal.data() + ((box.first + tap) * static_cast<std::size_t>(width) + x) * 4;
						for (int channel = 0; channel < 4; ++channel) sum[channel] += in[channel] * box.weights[tap];
					}
					std::uint8_t* out = bgra.data() + (static_cast<std::size_t>(top + y) * canvas + left + x) * 4;
					for (int channel = 0; channel < 4; ++channel)
						out[channel] = static_cast<std::uint8_t>(std::clamp(std::lround(sum[channel] * 255.0F), 0L, 255L));
				}
			}
			return true;
		}

		// 预乘转直通 alpha（设置页的 ImGui 按直通 alpha 混合）并上传成纹理。
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> Upload(ID3D11Device* device, std::vector<std::uint8_t>& bgra, int canvas)
		{
			for (std::size_t index = 0; index < bgra.size(); index += 4)
			{
				const unsigned alpha = bgra[index + 3];
				for (std::size_t channel = 0; channel < 3; ++channel)
					bgra[index + channel] = alpha ? static_cast<std::uint8_t>((std::min)(255u, (bgra[index + channel] * 255u + alpha / 2) / alpha)) : 0;
			}
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = desc.Height = static_cast<UINT>(canvas);
			desc.MipLevels = desc.ArraySize = 1;
			desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.Usage = D3D11_USAGE_IMMUTABLE;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			const D3D11_SUBRESOURCE_DATA data{ bgra.data(), static_cast<UINT>(canvas) * 4, 0 };
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
			if (SUCCEEDED(device->CreateTexture2D(&desc, &data, texture.GetAddressOf())))
				(void)device->CreateShaderResourceView(texture.Get(), nullptr, view.GetAddressOf());
			return view;
		}

		// 取缓存；需要重画时调用 rasterize。画不出来时同一份数据与尺寸不再重试（view 为空）。
		template <class Rasterize>
		TextureId Lookup(ID3D11Device* device, const std::string& key, const void* source, std::size_t size,
			std::optional<std::uint32_t> color, int canvas, int content, Rasterize rasterize)
		{
			if (!device || !source || canvas <= 0) return 0;
			content = std::clamp(content, 1, canvas);
			if (cachedDevice != device)
			{
				entries.clear();
				cachedDevice = device;
			}
			Entry& entry = entries[key];
			if (entry.source != source || entry.size != size || entry.color != color || entry.canvas != canvas || entry.content != content)
			{
				entry = {};
				entry.source = source;
				entry.size = size;
				entry.color = color;
				entry.canvas = canvas;
				entry.content = content;
				std::vector<std::uint8_t> bgra;
				if (rasterize(bgra)) entry.view = Upload(device, bgra, canvas);
			}
			return reinterpret_cast<TextureId>(entry.view.Get());
		}
	}

	TextureId Svg(ID3D11Device* device, const std::string& key, const std::string& svgUtf8, std::optional<std::uint32_t> color,
		int canvasPixels, int contentPixels)
	{
		if (svgUtf8.empty()) return 0;
		return Lookup(device, key, svgUtf8.data(), svgUtf8.size(), color, canvasPixels, contentPixels, [&](std::vector<std::uint8_t>& bgra)
			{
				return RasterizeSvg(color ? ReplacePlaceholder(svgUtf8, *color) : svgUtf8, canvasPixels, std::clamp(contentPixels, 1, canvasPixels), bgra);
			});
	}

	TextureId Png(ID3D11Device* device, const std::string& key, const std::vector<std::uint8_t>& png, int canvasPixels, int contentPixels)
	{
		if (png.empty()) return 0;
		return Lookup(device, key, png.data(), png.size(), std::nullopt, canvasPixels, contentPixels, [&](std::vector<std::uint8_t>& bgra)
			{
				return RasterizePng(png, canvasPixels, std::clamp(contentPixels, 1, canvasPixels), bgra);
			});
	}

	void Reset()
	{
		entries.clear();
		cachedDevice = nullptr;
	}
}
