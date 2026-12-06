#pragma once

#include <d2d1_1.h>
#include <d2d1helper.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace Inkeys::UI
{
	// 仅构造局部路径；正式主栏和启动预览分别管理缓存及设备资源。
	[[nodiscard]] inline HRESULT CreateSuperellipsePath(ID2D1Factory* factory,
		FLOAT width, FLOAT height, FLOAT n, int segments,
		ID2D1PathGeometry** output)
	{
		if (!factory || !output || width <= 0.f || height <= 0.f || n <= 0.f)
			return E_INVALIDARG;
		constexpr FLOAT pi = 3.14159265359F;
		FLOAT radius = (std::min)(width, height) / 2.0F;
		int cornerSegments = (std::max)(6, segments / 4);
		std::vector<D2D1_POINT_2F> points;
		points.reserve(static_cast<size_t>(cornerSegments + 1) * 4 + 1);

		auto AppendCorner = [&](FLOAT centerX, FLOAT centerY, FLOAT begin, FLOAT end)
			{
				for (int i = 0; i <= cornerSegments; i++)
				{
					FLOAT theta = begin + (end - begin)
						* static_cast<FLOAT>(i) / static_cast<FLOAT>(cornerSegments);
					FLOAT cosTheta = std::cos(theta);
					FLOAT sinTheta = std::sin(theta);
					FLOAT localX = radius * std::copysign(
						std::pow(std::abs(cosTheta), 2.0F / n), cosTheta);
					FLOAT localY = radius * std::copysign(
						std::pow(std::abs(sinTheta), 2.0F / n), sinTheta);
					points.emplace_back(D2D1::Point2F(
						centerX + localX, centerY + localY));
				}
			};

		// 路径固定在局部原点，位置变化时只更新廉价的平移几何。
		AppendCorner(width - radius, radius, -pi / 2.0F, 0.0F);
		AppendCorner(width - radius, height - radius, 0.0F, pi / 2.0F);
		AppendCorner(radius, height - radius, pi / 2.0F, pi);
		AppendCorner(radius, radius, pi, pi * 3.0F / 2.0F);
		points.emplace_back(points.front());

		std::vector<D2D1_BEZIER_SEGMENT> beziers;
		int pointCount = static_cast<int>(points.size()) - 1;
		if (pointCount < 3) return E_INVALIDARG;
		beziers.reserve(pointCount);
		for (int i = 0; i < pointCount; i++)
		{
			D2D1_POINT_2F p0 = points[(i - 1 + pointCount) % pointCount];
			D2D1_POINT_2F p1 = points[i];
			D2D1_POINT_2F p2 = points[(i + 1) % pointCount];
			D2D1_POINT_2F p3 = points[(i + 2) % pointCount];
			beziers.push_back({
				{ p1.x + (p2.x - p0.x) / 6.0F,
					p1.y + (p2.y - p0.y) / 6.0F },
				{ p2.x - (p3.x - p1.x) / 6.0F,
					p2.y - (p3.y - p1.y) / 6.0F },
				p2 });
		}

		Microsoft::WRL::ComPtr<ID2D1PathGeometry> nextLocalGeometry;
		HRESULT hr = factory->CreatePathGeometry(&nextLocalGeometry);
		if (FAILED(hr) || !nextLocalGeometry) return FAILED(hr) ? hr : E_FAIL;
		Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
		hr = nextLocalGeometry->Open(&sink);
		if (FAILED(hr) || !sink) return FAILED(hr) ? hr : E_FAIL;
		sink->BeginFigure(points.front(), D2D1_FIGURE_BEGIN_FILLED);
		sink->AddBeziers(beziers.data(), static_cast<UINT32>(beziers.size()));
		sink->EndFigure(D2D1_FIGURE_END_CLOSED);
		hr = sink->Close();
		if (FAILED(hr)) return hr;
		*output = nextLocalGeometry.Detach();
		return S_OK;
	}

	// 带显式圆角的版本。上面那个把半径写死成 min(w,h)/2（胶囊），UI3 面板 r=20、chip r=7
	// 这种"小圆角 + 超椭圆指数"套不上，所以另给一个：四个角各是一段超椭圆四分之一弧，
	// 弧与弧之间是直边 —— 直边必须用 AddLine，让贝塞尔去跨边会把边拱弯。
	// 缓存归调用方（键 w,h,n,r），别每帧新建路径几何。
	[[nodiscard]] inline HRESULT CreateSuperellipsePath(ID2D1Factory* factory,
		FLOAT width, FLOAT height, FLOAT n, FLOAT cornerRadius, int segments,
		ID2D1PathGeometry** output)
	{
		if (!factory || !output || width <= 0.f || height <= 0.f || n <= 0.f)
			return E_INVALIDARG;
		const FLOAT radius = (std::min)(cornerRadius, (std::min)(width, height) / 2.0F);
		if (!(radius > 0.f)) return E_INVALIDARG;
		constexpr FLOAT pi = 3.14159265359F;
		// 每角固定上限，堆上开定长数组；MSVC 不认变长数组。
		constexpr int MaxCornerSegments = 64;
		const int cornerSegments =
			(std::min)((std::max)(6, segments / 4), MaxCornerSegments);

		Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
		HRESULT hr = factory->CreatePathGeometry(&geometry);
		if (FAILED(hr) || !geometry) return FAILED(hr) ? hr : E_FAIL;
		Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
		hr = geometry->Open(&sink);
		if (FAILED(hr) || !sink) return FAILED(hr) ? hr : E_FAIL;

		// 顺时针：右上 → 右下 → 左下 → 左上，起点落在顶边右端。
		const FLOAT centerX[4] = { width - radius, width - radius, radius, radius };
		const FLOAT centerY[4] = { radius, height - radius, height - radius, radius };
		const FLOAT beginAngle[4] = { -pi / 2.0F, 0.0F, pi / 2.0F, pi };
		const FLOAT endAngle[4] = { 0.0F, pi / 2.0F, pi, pi * 3.0F / 2.0F };

		FLOAT previousX = 0.f;
		FLOAT previousY = 0.f;
		bool hasPrevious = false;
		D2D1_POINT_2F points[65]{};
		for (int corner = 0; corner < 4; corner++)
		{
			for (int i = 0; i <= cornerSegments; i++)
			{
				const FLOAT theta = beginAngle[corner] + (endAngle[corner] - beginAngle[corner])
					* static_cast<FLOAT>(i) / static_cast<FLOAT>(cornerSegments);
				const FLOAT cosTheta = std::cos(theta);
				const FLOAT sinTheta = std::sin(theta);
				points[i] = D2D1::Point2F(
					centerX[corner] + radius * std::copysign(
						std::pow(std::abs(cosTheta), 2.0F / n), cosTheta),
					centerY[corner] + radius * std::copysign(
						std::pow(std::abs(sinTheta), 2.0F / n), sinTheta));
			}

			if (!hasPrevious)
			{
				sink->BeginFigure(points[0], D2D1_FIGURE_BEGIN_FILLED);
			}
			else
			{
				// 直边：上一段弧的终点 → 这段弧的起点。胶囊情形两点重合，跳过以免零长线段。
				const FLOAT dx = points[0].x - previousX;
				const FLOAT dy = points[0].y - previousY;
				if (dx * dx + dy * dy > 1e-6F) sink->AddLine(points[0]);
			}

			// 弧内用三次贝塞尔串起来；控制柄只取本弧内的邻点，端点处退化成切向。
			for (int i = 0; i < cornerSegments; i++)
			{
				const D2D1_POINT_2F p0 = points[i > 0 ? i - 1 : i];
				const D2D1_POINT_2F p1 = points[i];
				const D2D1_POINT_2F p2 = points[i + 1];
				const D2D1_POINT_2F p3 = points[i + 2 <= cornerSegments ? i + 2 : i + 1];
				sink->AddBezier(D2D1::BezierSegment(
					D2D1::Point2F(p1.x + (p2.x - p0.x) / 6.0F, p1.y + (p2.y - p0.y) / 6.0F),
					D2D1::Point2F(p2.x - (p3.x - p1.x) / 6.0F, p2.y - (p3.y - p1.y) / 6.0F),
					p2));
			}

			previousX = points[cornerSegments].x;
			previousY = points[cornerSegments].y;
			hasPrevious = true;
		}

		sink->EndFigure(D2D1_FIGURE_END_CLOSED);
		hr = sink->Close();
		if (FAILED(hr)) return hr;
		*output = geometry.Detach();
		return S_OK;
	}
}
