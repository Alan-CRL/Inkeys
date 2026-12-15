module;

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module Inkeys.Drawing.Draw3.desktop_ink_snapshots;

export import draw3.uink_draw3_v11;
import draw3.uink_store;

export namespace Inkeys::Drawing::Draw3
{
	enum class DesktopInkOperation : uint8_t { Save, Load };
	enum class DesktopInkAdmission : uint8_t { Accepted, Closed, InvalidRequest, ReservationFailed, MissingSave };
	enum class DesktopInkResult : uint8_t { Succeeded, Failed, Canceled };
	enum class DesktopInkError : uint8_t
	{
		None, InvalidSnapshot, DirectoryFailed, ExportFailed, PublishFailed, ReadFailed,
		InvalidFile, ImportFailed, Exception, Closing
	};
	enum class DesktopInkCloseMode : uint8_t { Drain, Cancel };

	struct DesktopInkIdentity
	{
		draw3::uink::UInkGuid requestId;
		uint64_t clearGeneration = 0;
		draw3::uink::UInkGuid pageGuid;
	};

	// 多屏 8：不在场显示器的设备页（该屏局部像素，deviceGuid 为保存时的设备 GUID）。
	struct DesktopInkHiddenDisplay
	{
		draw3::uink::Draw3UInkDisplayDevice device;
		draw3::uink::Draw3UInkCanvasSnapshot page;
	};

	// 多屏 8：保存/读回时的桌面显示布局：当前在场的显示器（GUID 按身份确定）、是否主屏、画布窗口客户区原点
	// （虚拟桌面物理像素）与隐藏页。
	struct DesktopInkDisplayLayout
	{
		int32_t originX = 0, originY = 0;
		std::vector<draw3::uink::Draw3UInkDisplayDevice> displays;
		std::vector<bool> primary;
		std::vector<DesktopInkHiddenDisplay> hidden;
	};

	// D9：显示布局已知（在场或隐藏设备至少一个）时按屏拆分保存、写显式 Display 设备（单屏也一样）；布局未知时沿用旧格式。
	bool DesktopInkUsesDisplaySplit(const DesktopInkDisplayLayout& layout) noexcept;
	// 按身份确定的设备 GUID：同一身份在各文件中相同，便于对照。
	draw3::uink::UInkGuid DesktopInkDisplayGuid(std::string_view identity) noexcept;
	// 多屏 7：一块屏的设备页（屏内局部坐标）从保存时的几何变换到当前几何：位置随分辨率、线宽随缩放（与合并读回同一规则）。
	draw3::uink::Draw3UInkCanvasSnapshot TransformDesktopInkDisplayPage(const draw3::uink::Draw3UInkCanvasSnapshot& page,
		const draw3::uink::Draw3UInkDisplayDevice& saved, const draw3::uink::Draw3UInkDisplayDevice& current);
	// 保存：当前页按在场显示器拆分，再追加隐藏页（组号排在当前页之后，页身份取当前页）；devices 与返回的页一一对应。
	std::vector<draw3::uink::Draw3UInkCanvasSnapshot> SplitDesktopInkPage(const draw3::uink::Draw3UInkCanvasSnapshot& page,
		const DesktopInkDisplayLayout& layout, std::vector<draw3::uink::Draw3UInkDisplayDevice>& devices);
	// 读回/拓扑变化：各设备页按身份匹配当前布局，在场的合并成当前页（画布窗口客户区坐标），其余有内容的成为隐藏页。
	struct DesktopInkMergeResult
	{
		draw3::uink::Draw3UInkCanvasSnapshot page;
		std::vector<DesktopInkHiddenDisplay> hidden;
	};
	DesktopInkMergeResult MergeDesktopInkPages(std::span<const draw3::uink::Draw3UInkCanvasSnapshot> pages,
		std::span<const draw3::uink::Draw3UInkDisplayDevice> devices, const DesktopInkDisplayLayout& layout);

	class DesktopInkSnapshots;

	class DesktopInkRecoveryRegistration
	{
	public:
		DesktopInkRecoveryRegistration() = default;
		DesktopInkRecoveryRegistration(DesktopInkRecoveryRegistration&&) noexcept = default;
		DesktopInkRecoveryRegistration& operator=(DesktopInkRecoveryRegistration&&) noexcept = default;
		void Reset() noexcept { lease_.reset(); }

	private:
		friend class DesktopInkSnapshots;
		std::shared_ptr<void> lease_;
	};

	struct DesktopInkSaveRequest
	{
		DesktopInkIdentity identity;
		std::shared_ptr<const draw3::uink::Draw3UInkCanvasSnapshot> snapshot;
		// 同步准入时写入空登记句柄，恢复点销毁时注销其路径。
		DesktopInkRecoveryRegistration* registration = nullptr;
		// 多屏 8：设备画布总数 ≥ 2 时按屏拆分保存；为空或单屏时沿用旧格式。
		std::shared_ptr<const DesktopInkDisplayLayout> layout;
	};

	struct DesktopInkLoadRequest
	{
		DesktopInkIdentity identity;
		draw3::uink::UInkGuid saveRequestId;
		std::wstring archivePath; // 冷返桌面时额外核对当前 Clear 已确认的留档路径。
		// 多屏 8：读到多设备留档时按此布局合并，不在场的设备页放进回执的 hidden。
		std::shared_ptr<const DesktopInkDisplayLayout> layout;
	};

	struct DesktopInkCompletion
	{
		DesktopInkIdentity identity;
		DesktopInkOperation operation = DesktopInkOperation::Save;
		DesktopInkResult result = DesktopInkResult::Failed;
		DesktopInkError error = DesktopInkError::None;
		bool degraded = false;
		uint32_t systemError = 0;
		std::shared_ptr<const std::wstring> publishedPath;
		std::optional<draw3::uink::Draw3UInkCanvasSnapshot> snapshot;
		draw3::uink::Draw3UInkV11FallbackCounts fallbackCounts;
		std::vector<draw3::uink::UInkDiagnostic> diagnostics;
		std::vector<draw3::uink::UInkDiagnostic> readDiagnostics;
		// 多屏 8：多设备留档读回时不在场显示器的设备页。
		std::vector<DesktopInkHiddenDisplay> hidden;
		// 多屏 8：读到的是多设备留档（已按请求布局合并）；为 false 时坐标仍是保存时的窗口客户区坐标。
		bool splitDevices = false;
	};

	struct DesktopInkSnapshotsOptions
	{
		std::wstring root;
		float dpiScale = 1.0f;
		// 允许回调取回执。回调不得重入 Start 或 Close；上下文须存活至 Close 返回。
		void (*wake)(void*) noexcept = nullptr;
		void* wakeContext = nullptr;
	};

	struct DesktopInkSnapshotsTestHook
	{
		// 在后台线程执行，只在隔离测试中使用。
		void (*beforeWork)(void*, DesktopInkOperation, const DesktopInkIdentity&) = nullptr;
		void* context = nullptr;
		void (*afterSave)(void*, const DesktopInkCompletion&) noexcept = nullptr;

		struct LocalTime
		{
			uint16_t year, month, day, hour, minute, second, milliseconds;
		};
		LocalTime (*sampleLocalTime)(void*, const DesktopInkIdentity&) noexcept = nullptr;
	};

	struct DesktopInkSnapshotsDiagnostics
	{
		uint64_t accepted = 0;
		uint64_t committed = 0;
		uint64_t failed = 0;
		uint64_t pending = 0;
	};

	// 两个 L4 存储 worker 共用单行格式，调用点均在服务锁外。
	void WriteUInkReadLog(std::string_view scene, std::string_view operation, std::wstring_view path,
		const draw3::uink::UInkGuid& pageGuid, uint32_t pageNumber, const draw3::uink::UInkReadResult& read,
		const draw3::uink::UInkStoreReadFacts& facts, std::string_view error, uint64_t strokes, uint64_t splitUndo,
		const draw3::uink::Draw3UInkV11FallbackCounts& fallbacks, double readMs, double importMs,
		bool storedDegraded = false, std::string_view failureStage = {}) noexcept;
	struct UInkWriteLogFacts
	{
		bool sealed = false;
		bool tailUnconfirmed = false;
		const char* rollbackStage = nullptr;
		uint32_t rollbackSystemError = 0;
	};

	void WriteUInkWriteLog(std::string_view scene, std::string_view operation, std::wstring_view path,
		const draw3::uink::UInkGuid& pageGuid, uint32_t pageNumber, std::string_view stage, std::string_view error,
		uint32_t systemError, const draw3::uink::Draw3UInkV11FallbackCounts& fallbacks, double writeMs,
		bool prefixReadDegraded = false, UInkWriteLogFacts facts = {}) noexcept;

	class DesktopInkSnapshots
	{
	public:
		DesktopInkSnapshots();
		~DesktopInkSnapshots();
		DesktopInkSnapshots(const DesktopInkSnapshots&) = delete;
		DesktopInkSnapshots& operator=(const DesktopInkSnapshots&) = delete;

		// Close 后若仍有未取回执，Start 返回 false；通过 Take 取完后可重启。
		bool Start(DesktopInkSnapshotsOptions options, DesktopInkSnapshotsTestHook testHook = {}) noexcept;
		DesktopInkAdmission Save(DesktopInkSaveRequest request) noexcept;
		DesktopInkAdmission Load(DesktopInkLoadRequest request) noexcept;
		std::optional<DesktopInkCompletion> Take() noexcept;
		DesktopInkSnapshotsDiagnostics Diagnostics() const noexcept;
		// 排空已接收的保存；未开始的读取逐个以取消结算。
		void Close(DesktopInkCloseMode mode = DesktopInkCloseMode::Drain) noexcept;

	private:
		struct Impl;
		std::shared_ptr<Impl> impl_;
	};
}
