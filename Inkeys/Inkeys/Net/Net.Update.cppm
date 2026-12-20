module;

#include "../../IdtMain.h"

export module Inkeys.Net.Update;

export class EditionInfoClass
{
public:
	EditionInfoClass() {}
	EditionInfoClass(const EditionInfoClass& other) { cF(other); }
	EditionInfoClass& operator=(const EditionInfoClass& other)
	{
		if (this != &other) cF(other);
		return *this;
	}

private:
	void cF(const EditionInfoClass& other)
	{
		errorCode = other.errorCode;
		channel = other.channel;

		editionDate = other.editionDate;
		editionCode = other.editionCode;
		explain = other.explain;
		representation = other.representation;
		for (int i = 0; i < 10; i++) path[i] = other.path[i];
		path_size = other.path_size;
		fileSize.store(other.fileSize.load());

		hash_md5 = other.hash_md5;
		hash_sha256 = other.hash_sha256;
	}

public:
	int errorCode = 0;
	string channel;

	wstring editionDate;
	wstring editionCode;
	wstring explain;
	wstring representation;
	string path[10];
	int path_size = 0;
	atomic_ullong fileSize = 0;

	string hash_md5;
	string hash_sha256;
};
export EditionInfoClass GetEditionInfo(string channel, string arch);

export enum class AutomaticUpdateStateEnum : int
{
	UpdateNotStarted = 0, // 新版本检测未启动
	UpdateObtainInformation = 1, // 获取新版本信息中
	UpdateInformationFail = 2, // 下载版本信息失败
	UpdateInformationDamage = 3, // 下载版本信息损坏
	UpdateInformationUnStandardized = 4, // 下载版本信息不符合规范
	UpdateDownloading = 5, // 新版本正极速下载中
	UpdateDownloadFail = 6, // 下载最新版本软件失败
	UpdateDownloadDamage = 7, // 下载最新版本软件损坏
	UpdateRestart = 8, // 重启软件更新到最新版本
	UpdateLatest = 9, // 软件已经是最新版本
	UpdateNewer = 10, // 软件相对最新版本更新
	UpdateNew = 11, // 发现软件新版本
};
export extern IdtAtomic<AutomaticUpdateStateEnum> AutomaticUpdateState;
// 比较结果独立于下载阶段，未确认或目标已变化时返回 UpdateNotStarted。
export AutomaticUpdateStateEnum GetVersionComparison(const string& channel, const string& architecture);
export void RequestVersionCheck();

export class DownloadNewProgramStateClass
{
public:
	DownloadNewProgramStateClass()
	{
		downloadedSize.store(0);
		fileSize.store(0);
	}

	DownloadNewProgramStateClass(const DownloadNewProgramStateClass& other) { cF(other); }
	DownloadNewProgramStateClass& operator=(const DownloadNewProgramStateClass& other)
	{
		if (this != &other) cF(other);
		return *this;
	}
private:
	void cF(const DownloadNewProgramStateClass& other)
	{
		downloadedSize.store(other.downloadedSize.load());
		fileSize.store(other.fileSize.load());
	}

public:
	atomic_ullong downloadedSize;
	atomic_ullong fileSize;
};
export extern DownloadNewProgramStateClass downloadNewProgramState;

void splitUrl(string input_url, string& prefix, string& domain, string& path);
AutomaticUpdateStateEnum DownloadNewProgram(DownloadNewProgramStateClass* state, EditionInfoClass editionInfo, string url, string arch);

//程序自动更新
export extern bool mandatoryUpdate;
export extern bool inconsistentArchitecture;
wstring get_domain_name(wstring url);
wstring convertToHttp(const wstring& url);

export extern IdtAtomic<int> downloadLine;

export void AutomaticUpdate();

// 显式无窗口回归入口：只读取调用方提供的隔离更新指令，不启动网络或程序。
export int RunStagedUpdateJsonBoundaryProbe(const std::wstring& path,
	bool expectedValid) noexcept;
