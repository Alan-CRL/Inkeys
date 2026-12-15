module;

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

export module Inkeys.Drawing.Draw3.paged_ink_store;

export import draw3.uink_draw3_v11;

export namespace Inkeys::Drawing::Draw3
{
	// Desktop（C1.6b）：桌面活动区间文件，隐式 Workspace，路径 root\desktop-live\日期\。
	enum class PagedInkFileKind : uint8_t { Whiteboard, Presentation, Desktop };

	struct PagedInkFileNaming
	{
		PagedInkFileKind kind = PagedInkFileKind::Whiteboard;
		std::wstring presentationName;
		draw3::uink::UInkGuid presentationKey;
	};

	struct PagedInkLocalTime
	{
		uint16_t year, month, day, hour, minute, second, millisecond;
	};

	// 返回建议路径，发布时的同名冲突由 UInkPagedFileWriter 处理。
	std::wstring MakePagedInkPath(const std::wstring& root, const PagedInkFileNaming& naming,
		const PagedInkLocalTime& time, const draw3::uink::UInkGuid& fileGuid);

	// Append（C1.6b）：抬笔后把这一笔续接到盘上已确认版本之后；只在“崩溃重启后自动恢复墨迹”开启时提交。
	enum class PagedInkRequestKind : uint8_t { Clear, Full, Load, LoadPreviousInterval, LoadLane, Append, Rotate };
	enum class PagedInkAdmission : uint8_t { Accepted, Closed, FileFailed, InvalidRequest, ReservationFailed };
	enum class PagedInkResult : uint8_t { Succeeded, Failed, Merged, Canceled, FileFailed };
	enum class PagedInkError : uint8_t
	{
		None, PendingWrite, BoundaryMismatch, InvalidSnapshot, MissingPage, ExportFailed,
		SpliceFailed, ReadFailed, ImportFailed, FileCreateFailed, FileWriteFailed, Exception,
		AppendBaseMismatch // 盘上确认版本不是 Append 的基准修订（前面有写入失败或未准入），需整页补写
	};
	enum class PagedInkCloseMode : uint8_t { Drain, Cancel };

	// 页 GUID 由请求携带，revision 标识目录中已确认的页版本。
	struct PagedInkBoundaryIdentity
	{
		uint64_t generation = 0;
		uint64_t revision = 0;
		bool operator==(const PagedInkBoundaryIdentity&) const = default;
	};

	struct PagedInkRequestIdentity
	{
		draw3::uink::UInkGuid pageGuid;
		uint64_t revision = 0;
		uint64_t slotGeneration = 0;
		uint64_t loadGeneration = 0;
		std::optional<uint64_t> boundaryGeneration;
		PagedInkRequestKind kind = PagedInkRequestKind::Full;
		std::optional<int32_t> laneBinding; // LoadLane 的查询键；PPT 保存回执也携带原绑定。
		std::optional<uint64_t> presentationSession;
		uint64_t presentationBoundaryGeneration = 0;
	};

	struct PagedInkSaveRequest
	{
		PagedInkRequestIdentity identity;
		// Clear 请求以 Clear 结束；内存整页用 operations 和 intervalOrdinal 保留边界。
		draw3::uink::Draw3UInkCanvasSnapshot snapshot;
		// 有值时 snapshot 只包含当前区间，并要求匹配盘上确认边界。
		std::optional<PagedInkBoundaryIdentity> previousIntervalOnDisk;
		// 仅 Append：改动前的页修订。worker 只在盘上确认修订等于它时续接，snapshot 只含这一笔。
		uint64_t baseRevision = 0;
		// 多屏 8：同一页其他设备的画布（pageGuid 相同，deviceGuid 必填、互不相同且不同于主画布）。snapshot 是主画布，
		// 显式设备文件里其 deviceGuid 可空（取存储的主设备）。页元数据（页号、slideId、binding 等）以主画布为准。
		// Full：主画布与全部设备画布一次写入（写前登记）；文件中该页有、请求中没有的设备画布写空版本替代。
		// Clear：每个画布都以 Clear 结束，一次写入；边界与区间语义只作用于主画布，设备画布带各自的完整内容。
		// Append：各设备段一次续接（写前登记），主画布 strokes 可空；某设备画布尚不在文件中时以 AppendBaseMismatch 交给整页写入。
		std::vector<draw3::uink::Draw3UInkCanvasSnapshot> deviceSnapshots;
	};

	struct PagedInkLoadRequest
	{
		draw3::uink::UInkGuid pageGuid;
		uint64_t slotGeneration = 0;
		uint64_t loadGeneration = 0;
		std::optional<uint64_t> topologySession; // 重排预读独立于当前页导航，两者可同时在途。
	};

	struct PagedInkLoadLaneRequest
	{
		int32_t binding = 0;
		uint64_t slotGeneration = 0;
		uint64_t loadGeneration = 0;
		std::optional<uint64_t> presentationSession;
	};

	struct PagedInkLoadPreviousRequest
	{
		PagedInkLoadRequest load;
		PagedInkBoundaryIdentity boundary;
	};

	struct PagedInkFileState
	{
		bool failed = false;
		bool sealed = false;
		bool tailUnconfirmed = false;
		bool compacting = false; // 仅实时 FileState 使用，驱逐须另取许可。
	};

	struct PagedInkPageResult
	{
		PagedInkResult result = PagedInkResult::Failed;
		PagedInkError error = PagedInkError::None;
		std::optional<PagedInkBoundaryIdentity> confirmedBoundary;
		std::optional<uint64_t> confirmedRevision; // 实际读写的页版本，含无 Clear 边界的页。
		bool degraded = false;
		bool readDegraded = false; // 本次使用的区间存在读取降级。
		bool prefixReadDegraded = false;
		bool tailReadDegraded = false; // 无 Clear 的页仅有当前区间。
		uint64_t prefixSkippedBlocks = 0;
		uint64_t tailSkippedBlocks = 0;
		std::optional<draw3::uink::Draw3UInkCanvasSnapshot> snapshot;
		// 多屏 8：读取成功时为该页其他设备的画布（deviceGuid 已填，整页内容，不做边界裁剪；整页写入替代过的设备为空页）。
		// 任一设备画布读不出则整页失败；有跳过块时整页标记 readDegraded。
		std::vector<draw3::uink::Draw3UInkCanvasSnapshot> deviceSnapshots;
		std::optional<draw3::uink::UInkReadStatus> readStatus;
		std::optional<draw3::uink::UInkReadSummary> readSummary;
		draw3::uink::Draw3UInkV11FallbackCounts fallbackCounts;
		std::vector<draw3::uink::UInkDiagnostic> readDiagnostics;
		std::vector<draw3::uink::UInkDiagnostic> diagnostics;
		// 载入后准备的不透明载荷（C2a S3）：由 PagedInkStoreOptions::preparePage 在 worker 上生成，调用方自行解释。
		std::shared_ptr<void> prepared;
		double prepareMs = 0;
		double readMs = 0; // L2 整次调用包含 ioMs、解码及校验收尾。
		double ioMs = 0;
		double importMs = 0;
		uint64_t pageBytes = 0;
	};

	struct PagedInkPageMetadata
	{
		draw3::uink::UInkGuid pageGuid;
		uint32_t pageIndex = 0;
		uint32_t pageNumber = 0;
		std::optional<int32_t> slideId;
		int32_t binding = 0; // 有效 binding，缺省为 0。
		std::optional<int32_t> pageState;
		std::optional<int32_t> pageKind;
		// 显式比较：MSVC 模块中默认比较找不到 UInkGuid 的隐藏友元 operator==。
		bool operator==(const PagedInkPageMetadata& other) const noexcept
		{
			return pageGuid.Bytes() == other.pageGuid.Bytes() && pageIndex == other.pageIndex &&
				pageNumber == other.pageNumber && slideId == other.slideId && binding == other.binding &&
				pageState == other.pageState && pageKind == other.pageKind;
		}
	};

	struct PagedInkLanePage : PagedInkPageResult
	{
		// 读取失败时也保留已确认的元数据和修订，调用方可以识别冷页。
		PagedInkPageMetadata metadata;
	};

	struct PagedInkCompletion : PagedInkPageResult
	{
		PagedInkRequestIdentity identity;
		PagedInkFileState file;
		uint32_t systemError = 0;
		double queueMs = 0;
		double writeMs = 0;
		double workMs = 0;
		double workerMs = 0; // 出队至回执发布，含日志及 worker 收尾。
		uint64_t fileBytes = 0;
		std::vector<PagedInkLanePage> lanePages; // LoadLane 成功时，每项独立结算。
		uint64_t requestId = 0; // 隐藏自检在准入时登记的序号。
		bool saveDequeued = false; // 诊断用：区分已出队的保存和文件故障清退的保存。
	};

	const char* PagedInkWriteDiagnosticStage(const PagedInkCompletion& completion) noexcept;

	// 绘制线程先判定页版本，再取得存储许可，避免与写入、整理同时释放唯一副本。
	enum class PageUnloadResult { Unload, KeepUnconfirmed, KeepWriteFailed, KeepPersistenceOff, KeepLoading, KeepCurrent };

	struct PageUnloadState
	{
		bool current, persistenceEnabled, loading, writeFailed, fileHealthy;
		uint64_t pendingWrites;
		std::optional<uint64_t> confirmedRevision;
		uint64_t revision;
	};

	constexpr PageUnloadResult EvaluateUnload(const PageUnloadState& page) noexcept
	{
		if (page.current) return PageUnloadResult::KeepCurrent;
		if (!page.persistenceEnabled) return PageUnloadResult::KeepPersistenceOff;
		if (page.loading) return PageUnloadResult::KeepLoading;
		if (page.writeFailed || !page.fileHealthy) return PageUnloadResult::KeepWriteFailed;
		if (page.pendingWrites || page.confirmedRevision != page.revision) return PageUnloadResult::KeepUnconfirmed;
		return PageUnloadResult::Unload;
	}

	struct PagedInkEvictionState
	{
		std::optional<uint64_t> confirmedRevision;
		uint64_t currentRevision = 0;
		bool isCurrentPage = false;
		bool isLoadTarget = false;
		bool degraded = false;
	};

	bool IsPageEvictable(const PagedInkEvictionState& page, const PagedInkFileState& file) noexcept;

	struct PagedInkStoreOptions
	{
		std::wstring root;
		PagedInkFileNaming naming;
		draw3::uink::Draw3UInkV11PageContext pageContext;
		std::optional<std::string> hostId;
		draw3::uink::Draw3UInkV11ImportOptions importOptions;
		// 回执或整理结束后有待重试的驱逐时唤醒。回调不分配内存，可并发执行。
		// 可以调用 Take，但不得调用本服务的 Close 或 Drain，否则会死锁。
		// wakeContext 须存活至 Close 返回，返回后服务保证不再调用唤醒回调。
		void (*wake)(void*) noexcept = nullptr;
		void* wakeContext = nullptr;
		// 崩溃恢复会话的写前登记（C1.6b，可空）。worker 同步调用：建文件前登记候选路径、建好或整理替换后登记文件身份
		// （清除写前登记），整页类写入、搬页与多块图形追加前登记起点，写完后清除。
		// 候选路径或写前登记失败时拒绝这次写入；清除失败后，之后每次写入都先重新登记，覆盖残留的旧起点。
		// clearRecoveryFile 仅桌面 Rotate 使用：持久化“当前无活动区间文件”及该次 Clear 的代次。
		void* recoveryContext = nullptr;
		bool (*registerRecoveryFile)(void*, const std::wstring& path) noexcept = nullptr;
		bool (*registerRecoveryPending)(void*, const std::wstring& path, uint64_t start, uint8_t kind) noexcept = nullptr;
		bool (*clearRecoveryPending)(void*, const std::wstring& path) noexcept = nullptr;
		bool (*clearRecoveryFile)(void*, uint64_t clearGeneration) noexcept = nullptr;
		// 崩溃恢复接管（C1.6b，PPT）：worker 处理任何请求之前，把旧进程文件里各页的最新完整版本重新写进本服务的新文件，
		// 并按“已确认、修订 1”初始化目录；之后首次 LoadLane 等同本进程之前放映过这份文稿。pageContext.workspaceGuid
		// 须设为旧文件的 Workspace GUID。
		std::vector<draw3::uink::UInkCanvas> adoptPages;
		// 载入后准备（C2a S3，可空）：worker 在页快照导入成功后同步调用，把快照预先物化为调用方的不透明载荷
		// （最终几何、瓦片足迹与空间索引），随回执交给绘制线程直接接管，绘制线程不再逐笔计算。
		// 回调须线程安全、不得访问绘制线程状态、不得抛出；返回空表示不准备，调用方按原路径物化。
		std::shared_ptr<void> (*preparePage)(void* context,
			const draw3::uink::Draw3UInkCanvasSnapshot& snapshot) noexcept = nullptr;
		void* prepareContext = nullptr;
		// 桌面暂存即使恢复关闭也会写入，worker 在登记前取当前开关。
		bool (*recoveryEnabled)(void*) noexcept = nullptr;
		void* recoveryEnabledContext = nullptr;
		// 多屏 8：pageContext 为显式设备（implicitDevice = false）时的主设备；空时取 displays 的第一个。
		// 文件头把主设备排在第一位。之后可用 SetDisplayDevices 更换设备表。
		std::optional<draw3::uink::UInkGuid> primaryDevice;
	};

	// 多屏 8：崩溃恢复读出的一页。snapshot 是主画布（隐式设备；显式时为与 primary 相同的设备，缺省为文件头的
	// 第一个设备，即写入时的主设备），deviceSnapshots 是同页其他设备的画布。
	struct PagedInkRecoveredPage
	{
		draw3::uink::Draw3UInkCanvasSnapshot snapshot;
		std::vector<draw3::uink::Draw3UInkCanvasSnapshot> deviceSnapshots;
	};

	// 把恢复读取（ReadUInkStoreFilePrefix / ReadUInkStoreFile）的各画布按页分组导入，页序按各页首次出现的位置。
	// 主画布导入失败的页跳过；设备画布导入失败的单个画布跳过。
	std::vector<PagedInkRecoveredPage> ImportPagedInkRecoveredPages(const draw3::uink::UInkReadResult& read,
		const draw3::uink::Draw3UInkV11ImportOptions& options = {},
		const std::optional<draw3::uink::UInkGuid>& primaryDevice = std::nullopt) noexcept;

	// 仅供无窗口测试。
	struct PagedInkStoreTestHook
	{
		// 后台执行任务前调用，可阻塞或抛出异常。
		void (*beforeWork)(void*, const PagedInkRequestIdentity&) = nullptr;
		void* context = nullptr;
		// 回执已入队、唤醒尚未调用时在锁外执行。
		void (*beforeWake)(void*) noexcept = nullptr;
		// 损坏夹具在第一次读页前释放写句柄，以便原位修改文件。目录仍可用于读取。
		void (*beforeReadAfterClosingWriter)(void*, const std::wstring&) = nullptr;
		// 仍持有写句柄时，可从相同偏移读取损坏的磁盘夹具副本。返回值须存活至本次读取结束。
		const std::wstring* (*readPathOverride)(void*, const std::wstring&) = nullptr;
		// 预留成功后在服务锁内调用，须返回序号且不得重入服务。
		uint64_t (*recordAccepted)(void*) noexcept = nullptr;
		// 拼接前缀读盘成功后、校验前调用，可抛出异常。
		void (*afterSplicePrefixRead)(void*) = nullptr;
		uint64_t compactMinSupersededBytes = 8ull * 1024 * 1024;
		uint32_t compactMinSupersededPercent = 50;
		// 整理已纳入排空且仍可准入新请求时调用。
		void (*beforeCompact)(void*) noexcept = nullptr;
		// 空闲整理因驱逐许可等待时在服务锁内调用，不得重入服务。
		void (*onCompactBlockedByEviction)(void*) noexcept = nullptr;
		// 保存因驱逐许可等待时在服务锁内调用，不得重入服务。
		void (*onSaveBlockedByEviction)(void*) noexcept = nullptr;
#ifdef DRAW3_TESTING
		// 返回要在真实文件中写入无效 wire 标记的偏移，仅供损坏夹具使用。
		std::optional<uint64_t> (*corruptOffsetBeforeRead)(void*, const draw3::uink::UInkGuid&) noexcept = nullptr;
#endif
	};

	class PagedInkStore
	{
	public:
		explicit PagedInkStore(PagedInkStoreOptions options, PagedInkStoreTestHook testHook = {});
		~PagedInkStore();

		PagedInkAdmission Save(PagedInkSaveRequest request) noexcept;
		PagedInkAdmission Load(PagedInkLoadRequest request) noexcept;
		PagedInkAdmission LoadLane(PagedInkLoadLaneRequest request) noexcept;
		PagedInkAdmission LoadPreviousInterval(PagedInkLoadPreviousRequest request) noexcept;
		std::optional<PagedInkCompletion> Take() noexcept;
		void Drain();
		// 离开白板 / 结束放映时调用：排在已准入写入之后做一次不受空闲阈值限制的正序整理，不等待。
		void RequestOrderedCompact() noexcept;
		// 恢复开关重新打开时，即使桌面已冷也让 worker 补登记已有暂存文件。
		void RequestDesktopRecoveryRegistration() noexcept;
		// 桌面 Clear 后调用：排在已准入写入之后关闭当前文件（文件保留），下一次写入建新文件。pageGuid 只作队列身份。
		// clearGeneration 原样交给 clearRecoveryFile（与桌面 Clear 快照的代次一致）。
		PagedInkAdmission RotateFile(const draw3::uink::UInkGuid& pageGuid, uint64_t loadGeneration,
			uint64_t clearGeneration = 0) noexcept;
		void Close(PagedInkCloseMode mode = PagedInkCloseMode::Drain);
		// 多屏 8：更换文件的显示器设备表（线程安全，绘制线程可调）。primary 须在 devices 中，文件头把它排在第一位。
		// 与当前文件头不同时，worker 在下一个安全点（处理下一个写入之前，或空闲时）整文件重写：各页各设备画布按原内容
		// 读出写进新文件（隐式设备的旧画布归主设备；文件里仍有画布、却不在新表中的设备按原几何保留），原子替换后
		// 重新登记文件身份。还没有文件时只更新之后建文件用的设备表。重写失败时等下一次成功写入后的空闲或下一次调用再试，
		// 期间涉及未登记设备的写入以 FileWriteFailed 失败（页保脏）。设备无效、primary 不在其中或已关闭时返回 false。
		bool SetDisplayDevices(std::vector<draw3::uink::Draw3UInkDisplayDevice> devices,
			draw3::uink::UInkGuid primary) noexcept;

		std::wstring FilePath() const;
		bool PersistenceEnabled() const noexcept;
		PagedInkFileState FileState() const noexcept;
		// C1.6b：会话记录里没有残留的写前登记（恢复读取不会截掉已确认内容）。恢复结算的落盘判定用。
		bool RecoveryPendingSettled() const noexcept;
		// C1.6b：本服务启动时接管过旧进程的页（只返回一次 true）。绘制线程据此在当前页有墨迹时切到绘制。
		bool TakeAdoptedNotice() noexcept;
		// 成功后必须在实际释放完成时归还许可，持有期间不能调用 Drain 或 Close。
		// 只有不依赖磁盘的槽可以放宽文件健康要求。
		bool TryBeginEviction(bool requiresHealthyFile = true) noexcept;
		void EndEviction() noexcept;
		// 驱逐准备失败时留给下一次正常唤醒处理，避免分配失败时反复自唤醒。
		void RequestEvictionRetry() noexcept;
		// 屏障已解除时消费待重试标记，由绘制线程重新检查该存储的候选。
		bool TakeEvictionRetry() noexcept;

	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};
}
