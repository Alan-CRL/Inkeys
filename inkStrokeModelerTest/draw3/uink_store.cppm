module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

export module draw3.uink_store;

export import draw3.uink_codec;

export namespace draw3::uink
{
	// 一页的完整字节上限，取 UInkReadLimits::maxTopLevelObjectBytes 的默认值。
	inline constexpr uint64_t kUInkStoreMaxPageBytes = 32ull * 1024ull * 1024ull;

	struct UInkPageRange
	{
		uint64_t offset = 0;
		uint64_t length = 0;
		uint32_t pageIndex = 0;
		uint64_t writeSequence = 0;
		// 整理会改变最后一页，保留该页接续所需的编号。
		uint64_t nextContentId = 0;
		uint32_t lastUndoId = 0;
		// 最后一个内容块是否为 Clear：续接内容块时校验 Clear 前后的撤回组规则（SAVE-8）。
		bool lastIsClear = false;
	};

	// 多屏 8：页目录键 (pageGuid, deviceGuid)，一页在每个登记设备上可各有一个 Canvas；deviceGuid 为空即隐式 Device。
	struct UInkPageKey
	{
		std::array<uint8_t, 16> pageGuid{};
		std::optional<std::array<uint8_t, 16>> deviceGuid;

		UInkPageKey() = default;
		// 两个参数都必须给出：不提供由 UInkGuid 的隐式转换，旧的按 pageGuid 重载不会与按键重载混淆。
		UInkPageKey(const UInkGuid& page, const std::optional<UInkGuid>& device) : pageGuid(page.Bytes())
		{
			if (device) deviceGuid = device->Bytes();
		}
		bool operator==(const UInkPageKey&) const = default;
	};

	// 透明比较：先 pageGuid 后 deviceGuid（隐式设备排最前）。只给 pageGuid 字节即按页查找：
	// equal_range 得到该页全部设备画布；单设备文件里 find 得到该页唯一的画布（旧调用方式不变）。
	struct UInkPageKeyLess
	{
		using is_transparent = void;
		bool operator()(const UInkPageKey& left, const UInkPageKey& right) const noexcept
		{
			if (left.pageGuid != right.pageGuid) return left.pageGuid < right.pageGuid;
			return left.deviceGuid < right.deviceGuid;
		}
		bool operator()(const UInkPageKey& left, const std::array<uint8_t, 16>& right) const noexcept
		{
			return left.pageGuid < right;
		}
		bool operator()(const std::array<uint8_t, 16>& left, const UInkPageKey& right) const noexcept
		{
			return left < right.pageGuid;
		}
	};

	struct UInkPageDirectory
	{
		// 同一个写入器只写一个 Workspace 的第 0 层；多屏 8 起按 (pageGuid, deviceGuid) 作键。
		std::map<UInkPageKey, UInkPageRange, UInkPageKeyLess> pages;
		uint64_t supersededBytes = 0;
		std::optional<UInkGuid> lastPageGuid;
		// 多屏 8：最后一个 Canvas 的设备（隐式设备为空），与 lastPageGuid 一起确定可续接的画布。
		std::optional<UInkGuid> lastDeviceGuid;
		uint64_t nextContentId = 0;
		uint32_t lastUndoId = 0;
		bool lastIsClear = false;
		UInkStreamContext context;
	};

	struct UInkStoreWriteResult
	{
		bool success = false;
		uint32_t systemError = 0;
		std::vector<UInkDiagnostic> diagnostics;
		// Create 发布成功后即记录实际绝对路径，包括发布后重开失败的情况。
		bool published = false;
		std::wstring publishedPath;
		const char* failureStage = nullptr; // 失败阶段不依赖诊断明细分配。
		const char* rollbackStage = nullptr;
		uint32_t rollbackSystemError = 0;
	};

	enum class UInkStoreCompactReopen : uint8_t { NotAttempted, Succeeded, Failed };

	struct UInkStoreCompactResult : UInkStoreWriteResult
	{
		// 替换成功即提交新目录；success 还要求新文件重开成功。
		bool replacementCommitted = false;
		UInkStoreCompactReopen reopen = UInkStoreCompactReopen::NotAttempted;
		uint32_t reopenSystemError = 0;
	};

	// 按调用方限额整读自检后写入完整快照。不覆盖现有文件，发布成功即提交。
	UInkStoreWriteResult PublishUInkSnapshotFile(const std::wstring& basePath,
		const UInkHeader& header, const std::optional<UInkHeaderExtension>& headerExtension,
		const UInkCanvas& canvas, const UInkReadLimits& limits = {}) noexcept;
	// 多屏 8：同一页在多个设备上的画布一次性发布（每个设备一个 Canvas，设备须在 headerExtension 中登记且互不相同）。
	// 只有一个画布时等同上一个重载。
	UInkStoreWriteResult PublishUInkSnapshotFile(const std::wstring& basePath,
		const UInkHeader& header, const std::optional<UInkHeaderExtension>& headerExtension,
		std::span<const UInkCanvas> canvases, const UInkReadLimits& limits = {}) noexcept;

	// 多屏 8：一次多设备续接中某个设备画布的一段。pageIdentity 是该画布的 Canvas 字段（content 须为空，
	// 只用于身份核对与写前自检），blocks 的编号接在该画布目录项的 nextContentId / lastUndoId 之后。
	struct UInkContentAppend
	{
		const UInkCanvas* pageIdentity = nullptr;
		std::span<const UInkContent> blocks;
	};

	class UInkPagedFileWriter
	{
	public:
		// 在同目录发布一份新文件，路径冲突时加后缀。通过 Path() 取得实际路径。
		static std::unique_ptr<UInkPagedFileWriter> Create(const std::wstring& basePath,
			const UInkHeader& header, const std::optional<UInkHeaderExtension>& headerExtension,
			const UInkCanvas& firstPage, UInkStoreWriteResult& result) noexcept;
		// 多屏 8：首页在多个设备上的画布随文件一次发布（同 pageGuid 与 pageIndex、设备各不相同且均已登记）。
		// 一个画布时等同上一个重载。
		static std::unique_ptr<UInkPagedFileWriter> Create(const std::wstring& basePath,
			const UInkHeader& header, const std::optional<UInkHeaderExtension>& headerExtension,
			std::span<const UInkCanvas> firstPage, UInkStoreWriteResult& result) noexcept;

		~UInkPagedFileWriter() noexcept;
		UInkPagedFileWriter(const UInkPagedFileWriter&) = delete;
		UInkPagedFileWriter& operator=(const UInkPagedFileWriter&) = delete;

		// 追加本页的完整版本，落盘后更换目录项。多屏 8 起画布可属于任一登记设备，按 (pageGuid, deviceGuid) 替换。
		UInkStoreWriteResult AppendPage(const UInkCanvas& canvas) noexcept;
		// 多屏 8：多个画布（通常是同一页的各设备画布）的完整版本在一次写入—Flush 中依次追加，(pageGuid, deviceGuid)
		// 互不相同；同一页的画布写入后须共用 pageIndex（与批内及文件中未被替代的同页画布一致），否则拒绝。
		// 任一失败整体回截；回截也失败时（IsTailUnconfirmed）盘上可能留下前几个画布的新版本、后几个仍是旧版本。
		// 因此多于一个画布时 L4 必须在调用前持久化写前登记的起点（FileBytes()），失败（含回截失败、封闭）时保留登记，
		// 恢复时截到登记起点，保证同有同无。
		UInkStoreWriteResult AppendPage(std::span<const UInkCanvas> canvases) noexcept;
		// 只向文件中最后一个 Canvas 续接内容块（SAVE-7/8）。pageIdentity 是该页的 Canvas 字段（content 须为空，
		// 仅用于写前自检）；blocks 的 contentId 必须接在目录的 nextContentId 之后。写入—Flush—失败回截协议同 AppendPage。
		// 页尚未写过、不是最后一个 Canvas 或追加后超过单页上限时拒绝，由 L4 改用 AppendPage。
		// 多屏 8 起按 pageIdentity 的 (pageGuid, deviceGuid) 定位画布。
		UInkStoreWriteResult AppendContent(const UInkCanvas& pageIdentity,
			std::span<const UInkContent> blocks) noexcept;
		// 多屏 8：一笔跨屏拆成的各设备段在一次写入—Flush 中续接（各段画布须已在文件中，(pageGuid, deviceGuid) 互不相同）。
		// 位于文件末尾的那个画布原地续接并最先写；其余画布在同一次写入里按字节原样搬到末尾再接上各自的块
		// （等同 RelocatePage + AppendContent），最后写的成为最后 Canvas。任一失败整体回截。
		// 本次写入跨多个块，L4 必须写前登记起点（FileBytes()），恢复时截到登记起点，保证两段同有同无；
		// 回截失败（IsTailUnconfirmed）时盘上可能只有前一段，登记必须保留到恢复。
		UInkStoreWriteResult AppendContent(std::span<const UInkContentAppend> parts) noexcept;
		// 把已落盘的这一页最新版本按字节原样追加到文件末尾，使其成为最后一个 Canvas（FILE-8、SAVE-7/10/12）；
		// 旧页段计入被替代字节。已是最后一个 Canvas 时直接成功。
		// 多屏 8：该页须只有一个画布（单设备），有多个设备画布时拒绝，改用按键的重载。
		UInkStoreWriteResult RelocatePage(const UInkGuid& pageGuid) noexcept;
		// 多屏 8：按 (pageGuid, deviceGuid) 搬一个设备画布。
		UInkStoreWriteResult RelocatePage(const UInkPageKey& key) noexcept;
		// 替换失败时保留旧目录；不论替换结果，只要重开失败就封闭写入器。替换后按路径重开，核对重开的正是
		// 替换进去的文件（卷、文件索引与长度；卷不支持稳定文件 ID 时不比索引），不符时封闭并报告
		// compact.reopenIdentity（replacementCommitted 仍为 true）。
		UInkStoreCompactResult Compact() noexcept;

		// 多屏 8：整文件重写为新文件（设备表变化等 SAVE-18 情形）。
		// BeginRewrite 在同目录建临时文件，写 Header 与新的 Header Extension（deviceNum/workspaceNum 由扩展计算，
		// pageNum 在提交时按写入的不同 pageGuid 数填写，其余字段沿用 header）；RewriteCanvas 按新上下文编码、自检后
		// 依次写入每个画布（每个 (pageGuid, deviceGuid) 一次，同一 pageGuid 的画布 pageIndex 须相同，Workspace 与
		// Device 按新扩展校验）；CommitRewrite Flush 后以 MOVEFILE_REPLACE_EXISTING | WRITE_THROUGH 原子替换原文件
		// （提交点）并重开，重开后同 Compact 核对文件身份（不符报告 rewrite.reopenIdentity），结果语义同 Compact。
		// 进行中原文件与目录不变，可照常 ReadUInkPage 读出旧页；其他写入与整理一律拒绝。
		// 任一步失败或 AbortRewrite 都删除临时文件、保留原文件与目录（替换之后的重开失败除外，同 Compact）。
		// 临时文件删不掉（如被占用）时写入器保留所有权，在之后的整理、重写、放弃重写与关闭时再删，并报告 temp.cleanup。
		UInkStoreWriteResult BeginRewrite(const UInkHeader& header,
			const std::optional<UInkHeaderExtension>& headerExtension) noexcept;
		UInkStoreWriteResult RewriteCanvas(const UInkCanvas& canvas) noexcept;
		UInkStoreCompactResult CommitRewrite() noexcept;
		// 同时重试之前删不掉的临时文件；仍有删不掉的时 success 为 false，failureStage 为 temp.cleanup。
		UInkStoreWriteResult AbortRewrite() noexcept;
		bool IsRewriting() const noexcept;
		void Close() noexcept;

		const std::wstring& Path() const noexcept;
		const UInkPageDirectory& Directory() const noexcept;
		bool IsSealed() const noexcept;
		// 尾部未确认时页目录是最后确认的快照，L4 不得据此驱逐任何页。
		bool IsTailUnconfirmed() const noexcept;
		uint64_t SupersededBytes() const noexcept;
		uint64_t FileBytes() const noexcept;

#ifdef DRAW3_TESTING
		// 在保留写句柄的情况下构造原位损坏，用于验证后续写入和整理。
		bool OverwriteByteForTesting(uint64_t offset, std::byte value) noexcept;
#endif

	private:
		UInkPagedFileWriter();
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};

	// 存储层的 I/O 与范围校验事实独立于 L1 的文件内诊断。
	struct UInkStoreReadFacts
	{
		uint64_t bytesRead = 0;
		uint64_t rangeStart = 0;
		double ioMs = 0; // 打开文件至关闭句柄，含定位、缓冲分配和读取。
		const char* failureStage = nullptr;
		UInkDiagnosticCode failureCode = UInkDiagnosticCode::None;
		uint32_t systemError = 0;
	};

	// 使用目录的范围与解析上下文。成功或部分恢复时 document 内有一个 Canvas。
	// 多屏 8：该页须只有一个画布（单设备）；有多个设备画布时以 page.device 失败，改用按键的重载。
	UInkReadResult ReadUInkPage(const std::wstring& path, const UInkPageDirectory& directory,
		const UInkGuid& pageGuid, const UInkReadLimits& limits = {}, UInkStoreReadFacts* facts = nullptr) noexcept;
	// 多屏 8：读一个设备画布；读出的 Canvas 的 pageGuid 与 deviceGuid 须与键一致，否则按 page.canvas 失败。
	// 一页的全部设备画布用 directory.pages.equal_range(pageGuid.Bytes()) 列出后逐个读取。
	UInkReadResult ReadUInkPage(const std::wstring& path, const UInkPageDirectory& directory,
		const UInkPageKey& key, const UInkReadLimits& limits = {}, UInkStoreReadFacts* facts = nullptr) noexcept;
	// 整读后按完整 Canvas 唯一键去重，再按页号和最后出现位置排序。
	// 一次性快照可检查去重前的页数，拒绝同一身份的重复 Canvas。
	UInkReadResult ReadUInkStoreFile(const std::wstring& path,
		const UInkReadLimits& limits = {}, uint64_t* canvasCountBeforeDeduplication = nullptr,
		UInkStoreReadFacts* facts = nullptr) noexcept;
	// 崩溃恢复：只读文件开头 prefixBytes 字节（超过实际长度时按实际长度），整流解码后同样按页去重。
	// 写前登记判定半页时，用登记的起点截断，使该次未写完的整页或图形组整体不进入解码。
	UInkReadResult ReadUInkStoreFilePrefix(const std::wstring& path, uint64_t prefixBytes,
		const UInkReadLimits& limits = {}, UInkStoreReadFacts* facts = nullptr) noexcept;

	// 仅供无窗口测试，每个标志在下一次对应的 IO 上消耗；failDeleteTemp 在复位前一直生效（模拟持续占用）。
	struct UInkStoreTestFaultInjection
	{
		bool shortWrite = false;
		bool failFlush = false;
		bool failTruncate = false;
		bool failMove = false;
		bool failReopen = false;
		bool failDeleteTemp = false;
		bool failReopenIdentity = false; // 整理或重写替换后，重开的文件身份核对失败
	};

	void SetUInkStoreTestFaultInjection(const UInkStoreTestFaultInjection& faults) noexcept;
	void ResetUInkStoreTestFaultInjection() noexcept;
}
