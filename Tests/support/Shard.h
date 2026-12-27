#pragma once

// 把一个由大矩阵组成的自检拆给多个进程并行。各分片依次询问 Take()，同一位置只有一个分片会执行；
// 全部分片合起来等于完整的矩阵。没有设置分片时（默认）全部执行。
namespace Inkeys::Testing
{
	struct ShardState
	{
		int index = 0;
		int count = 1;
		int next = 0;
	};
	inline ShardState shard;

	inline bool TakeShard() noexcept { return shard.next++ % shard.count == shard.index; }
}
