#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct ID3D11Device;

// 设置页共用的图标纹理：把 SVG / PNG 图标按给定像素光栅化一次，上传成 D3D11 纹理缓存起来。
// 插件页的插件图标与组件页的组件图标（与主栏同款）都用它。只在设置页的渲染线程上调用；
// 设置页的设备重建或释放资源时调用 Reset。
extern "C++" {
namespace Inkeys::UI::Setting::IconTextures
{
	// 返回值可直接转成 ImTextureID（0 表示画不出来，调用方改画默认字形）。纹理是直通 alpha 的 BGRA。
	using TextureId = std::uintptr_t;

	// canvasPixels：纹理边长（正方形）；contentPixels：图标按比例缩放后所占的最大边长，居中，四周透明。
	// key 标识这个图标位置（同一 key 的数据、颜色或尺寸变了就重画）。
	// color：SVG 里主栏图标的占位色 rgba(10,0,7,0) 换成这个颜色（0xAARRGGBB，含不透明度）；为空时按原样绘制。
	TextureId Svg(ID3D11Device* device, const std::string& key, const std::string& svgUtf8, std::optional<std::uint32_t> color,
		int canvasPixels, int contentPixels);
	TextureId Png(ID3D11Device* device, const std::string& key, const std::vector<std::uint8_t>& png,
		int canvasPixels, int contentPixels);

	void Reset();
}
}
