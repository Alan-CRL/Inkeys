#pragma once

#include <cstdint>

namespace Inkeys::Launch::Timeline
{
	// 仅显式性能会话可用。事件编号在一轮进程内唯一，0 表示未记录。
	std::uint64_t Record(const char* event, std::uint64_t related = 0, unsigned tool = 0,
		unsigned workspace = 0, std::int64_t tileX = 0, std::int64_t tileY = 0, std::uint64_t items = 0) noexcept;

	// 只在实际落地调用栈内关联瓦片。普通重放及后续帧的重建不推定为纠正造成。
	class Correction final
	{
	public:
		explicit Correction(std::uint64_t items) noexcept;
		~Correction();
		Correction(const Correction&) = delete;
		Correction& operator=(const Correction&) = delete;
		void Finish(bool applied, bool deferred) noexcept;
	private:
		std::uint64_t id_, previous_;
	};
	void Tile(const char* path, std::int64_t x, std::int64_t y, std::uint64_t items) noexcept;
}
