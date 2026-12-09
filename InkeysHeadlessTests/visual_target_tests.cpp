#include "../Inkeys/Inkeys/CV/VisualMotionTracker.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <vector>
#include <utility>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

namespace
{
	using namespace Inkeys::CV;
	constexpr int Width = 960, Height = 540;
	int casesRun = 0;
	std::string Environment(const char* name)
	{
		char* value = nullptr; std::size_t size = 0;
		if (_dupenv_s(&value, &size, name) != 0 || !value) return {};
		std::string result(value); std::free(value); return result;
	}
	bool SelectedCase(const std::string& name)
	{
		static const auto selected = Environment("INKEYS_TARGET_CASE");
		const bool run = selected.empty() || selected == name;
		if (run) ++casesRun; return run;
	}
	bool Detailed()
	{
		static const bool enabled = !Environment("INKEYS_TARGET_DETAIL").empty(); return enabled;
	}
	struct Sample { double camera = 0, time = 0; bool blank = false; };
	double Quantile(std::vector<double> values, double q)
	{
		if (values.empty()) return 0;
		std::sort(values.begin(), values.end());
		return values[static_cast<std::size_t>(q * (values.size() - 1))];
	}
	cv::Mat Document(int width, int height, bool periodic = false)
	{
		cv::Mat image(height, width, CV_8UC1, cv::Scalar(255));
		const char* paragraphs[] = {
			"The library opens early on weekdays.", "Read the next section before editing.",
			"A short note can explain the result.", "Tables show the measured differences.",
			"Please keep a copy of this document.", "The garden path turns near the lake.",
			"Each page contains ordinary sentences.", "Small changes should remain readable.",
			"Use the same example for comparison.", "The final chapter describes the method.",
			"A new paragraph starts below the title.", "Measurements are recorded separately."
		};
		for (int row = 0, y = 19; y < height - 8; ++row, y += 23)
		{
			std::string text = periodic ? "Repeated text repeated text repeated text" :
				std::to_string(row + 1) + ". " + paragraphs[(row * 7 + row / 11) % 12];
			cv::putText(image, text, { 10, y }, cv::FONT_HERSHEY_SIMPLEX, .42, cv::Scalar(25), 1, cv::LINE_AA);
		}
		return image;
	}
	cv::Mat Background()
	{
		cv::Mat image(Height, Width, CV_8UC1, cv::Scalar(225));
		for (int y = 18; y < Height; y += 21)
			for (int x = 6; x < Width; x += 115)
				cv::putText(image, "Menu Open Save", { x, y }, cv::FONT_HERSHEY_SIMPLEX,
					.36, cv::Scalar(65), 1, cv::LINE_AA);
		return image;
	}
	cv::Mat Image(const cv::Mat& document, const cv::Mat& background, cv::Rect pane, const Sample& sample)
	{
		auto image = background.clone();
		if (sample.blank) { image(pane).setTo(255); return image; }
		cv::Mat visible;
		// GT来自不可变正文的绝对相机位置；不递推warp，也不使用Tracker结果生成下一帧。
		cv::getRectSubPix(document, pane.size(), { (pane.width - 1) * .5f,
			static_cast<float>(sample.camera + (pane.height - 1) * .5) }, visible);
		visible.copyTo(image(pane));
		return image;
	}
	MotionFrame Frame(const cv::Mat& image, std::uint64_t sequence, double time)
	{
		return { { image.ptr<std::uint8_t>(), image.step[0] * image.rows, image.step[0],
			image.cols, image.rows, MotionPixelFormat::Gray8 }, time, sequence, true };
	}
	int RunCase(const std::string& name, cv::Rect pane, const std::vector<Sample>& samples,
		bool expectMotion = true, bool periodic = false)
	{
		if (!SelectedCase(name)) return 0;
		const auto background = Background();
		const auto document = Document(pane.width, pane.height * 14 + 200, periodic);
		VisualMotionTracker tracker;
		auto firstImage = Image(document, background, pane, samples.front());
		const auto initial = tracker.Initialize(Frame(firstImage, 1, samples.front().time));
		int correct = 0, accepted = 0, wrong = 0, held = 0, maxHeld = 0, paused = 0;
		std::vector<double> allErrors, acceptedErrors, durations;
		double lastCorrect = samples.front().time, maxGap = 0, finalError = 0;
		std::uint64_t hash = 1469598103934665603ULL;
		std::string firstFailure;
#ifndef INKEYS_VISUAL_TARGET_BASELINE
		std::unique_ptr<TrackerDebugSnapshot> debug;
		if (Detailed()) debug = std::make_unique<TrackerDebugSnapshot>();
#endif
		for (std::size_t i = 1; i < samples.size(); ++i)
		{
			auto image = Image(document, background, pane, samples[i]);
			// 完整像素指纹只用于证明A/B输入相同，绝不参与运动判断。
			for (int y = 0; y < image.rows; ++y) for (int x = 0; x < image.cols; ++x)
			{ hash ^= image.at<std::uint8_t>(y, x); hash *= 1099511628211ULL; }
			const auto begin = std::chrono::steady_clock::now();
#ifndef INKEYS_VISUAL_TARGET_BASELINE
			const auto result = tracker.Process(Frame(image, i + 1, samples[i].time), debug.get());
#else
			const auto result = tracker.Process(Frame(image, i + 1, samples[i].time));
#endif
			durations.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
			const double expected = samples.front().camera - samples[i].camera;
			const double error = std::hypot(result.total.x, result.total.y - expected);
			allErrors.push_back(error); finalError = error;
#ifndef INKEYS_VISUAL_TARGET_BASELINE
			if (Detailed()) std::cout << "TARGET_FRAME name=" << name << " sequence=" << i+1 << " time=" << samples[i].time
				<< " expected=" << expected << " total=" << result.total.y << " accepted=" << result.accepted << " reason=" << MotionReasonName(result.reason)
				<< " support=" << debug->targetSupport.minX << "," << debug->targetSupport.minY << "," << debug->targetSupport.maxX << "," << debug->targetSupport.maxY
				<< " identity_tiles=" << result.statistics.identityTiles << " contradictions=" << result.statistics.identityContradictions << " identity_score=" << result.statistics.identityScore
				<< " check=" << TrackerDebugCheckName(debug->firstFailure) << " margin=" << result.statistics.ambiguityMargin
				<< " primary=" << MotionReasonName(result.statistics.primaryReason) << " expected_blocks=" << result.statistics.expectedBlocks << " verified_blocks=" << result.statistics.verifiedBlocks
				<< " templates=" << result.statistics.templateCount << " matched=" << result.statistics.matchedTemplates << " independent=" << result.statistics.independentBlocks
				<< " mature=" << result.statistics.targetPoints << " provisional=" << result.statistics.provisionalPoints << " inliers=" << result.statistics.inliers
				<< " flow=" << debug->mainMotion.flow.x << "," << debug->mainMotion.flow.y << " unique=" << debug->mainMotion.cells
				<< " candidate0=" << debug->localCandidates[0].flow.x << "," << debug->localCandidates[0].flow.y << "," << debug->localCandidates[0].cells << "," << debug->localCandidates[0].points
				<< " candidate1=" << debug->localCandidates[1].flow.x << "," << debug->localCandidates[1].flow.y << "," << debug->localCandidates[1].cells << "," << debug->localCandidates[1].points
				<< " candidate2=" << debug->localCandidates[2].flow.x << "," << debug->localCandidates[2].flow.y << "," << debug->localCandidates[2].cells << "," << debug->localCandidates[2].points
				<< " keyframe=" << result.statistics.usedKeyframe << " coarse_ms=" << result.statistics.coarseMatchMs << " flow_ms=" << result.statistics.opticalFlowMs << '\n';
			if (Detailed() && !result.accepted && !Environment("INKEYS_TARGET_POINTS").empty())
				for (std::size_t pointIndex = 0; pointIndex < debug->pointCount; ++pointIndex)
				{
					const auto& point = debug->points[pointIndex];
					if (point.targetMember && point.fbValid) std::cout << "TARGET_POINT sequence=" << i + 1 << " point=" << pointIndex
						<< " reference=" << point.reference.x << "," << point.reference.y << " refined=" << point.refined.x << "," << point.refined.y
						<< " inlier=" << point.inlier << " weight=" << point.fitWeight << '\n';
				}
#endif
			if (result.accepted) { ++accepted; acceptedErrors.push_back(error); if (error > 5) ++wrong; }
			const bool tracked = error <= 2 && (result.accepted || samples[i].camera == samples[i - 1].camera);
			if (tracked) { ++correct; held = 0; lastCorrect = samples[i].time; }
			else { ++held; maxHeld = std::max(maxHeld, held); maxGap = std::max(maxGap, samples[i].time - lastCorrect); }
			paused += result.state == MotionState::Paused;
			if (!tracked && firstFailure.empty()) firstFailure = std::to_string(i + 1) + ":" + MotionReasonName(result.reason);
		}
		const auto count = samples.size() - 1;
		const double rate = static_cast<double>(correct) / count;
		const double maxAccepted = acceptedErrors.empty() ? 0 : *std::max_element(acceptedErrors.begin(), acceptedErrors.end());
		const bool passed = expectMotion ? initial.accepted && rate >= .95 && wrong == 0 && paused == 0 &&
			Quantile(acceptedErrors, .95) <= 2 && maxAccepted <= 5 && finalError <= 3 && maxHeld <= 2 && maxGap <= .350001
			: wrong == 0 && accepted == 0;
		std::cout << std::setprecision(10) << "TARGET_BENCH name=" << name << " frames=" << count
			<< " initialized=" << initial.accepted << " accepted=" << accepted << " correct=" << correct
			<< " wrong=" << wrong << " paused=" << paused << " all_p95=" << Quantile(allErrors, .95)
			<< " accepted_p95=" << Quantile(acceptedErrors, .95) << " accepted_max=" << maxAccepted
			<< " final_error=" << finalError << " max_held=" << maxHeld << " max_gap_s=" << maxGap
			<< " process_p50_ms=" << Quantile(durations, .5) << " process_p95_ms=" << Quantile(durations, .95)
			<< " pixel_fnv64=" << hash << " first=" << firstFailure << " pass=" << passed << '\n';
		return passed ? 0 : 1;
	}
	std::vector<Sample> Natural(int paneHeight, double speed, double hz)
	{
		std::vector<Sample> result{ { 120, 0 } };
		double camera = 120;
		const auto append = [&](double offset) { camera += offset; result.push_back({ camera, result.size() / hz }); };
		for (int i = 0; i < 6; ++i) append(paneHeight * speed / hz);
		for (int i = 0; i < 6; ++i) append(-paneHeight * speed / hz);
		for (double jitter : { 2., -3., 1., 5., -5., 0., 0., 0. }) append(jitter);
		return result;
	}
	int IdentityCases()
	{
		int failures=0;
		const auto background=Background();
		const cv::Rect target(70,135,480,270), neighbor(670,150,240,210);
		const auto content=Document(target.width,4000), animation=Document(neighbor.width,4000);
		const auto compose=[&](double main, double other) {
			auto canvas=Image(content,background,target,{120+main,0});
			return Image(animation,canvas,neighbor,{300+other,0});
		};
		if (SelectedCase("identity_animation"))
		{
			VisualMotionTracker tracker; auto first=compose(0,0); auto initial=tracker.Initialize(Frame(first,1,0));
			double main=0; unsigned correct=0, wrong=0; std::uint64_t identity=0;
			for(unsigned i=1;i<=24;++i)
			{
				// 先仅正文运动形成身份，再引入旁侧独立动画；停止/反向不能换目标。
				main+=i<=9?10:i<=13?0:-10;
				auto frame=compose(main,i<=4?0:(i-4)*13);
				const auto result=tracker.Process(Frame(frame,i+1,i*.1));
				const double error=std::hypot(result.total.x,result.total.y+main);
				correct+=error<=2 && result.accepted; wrong+=result.accepted && error>5;
#ifndef INKEYS_VISUAL_TARGET_BASELINE
				if (result.statistics.targetId) {if (!identity) identity=result.statistics.targetId; else if(identity!=result.statistics.targetId) ++wrong;}
#endif
			}
			const bool pass=initial.accepted && correct>=23 && wrong==0;
			std::cout<<"IDENTITY_BENCH name=identity_animation frames=24 correct="<<correct<<" wrong="<<wrong<<" pass="<<pass<<'\n'; failures+=!pass;
		}
		if (SelectedCase("two_equal_targets"))
		{
			const cv::Rect left(20,130,400,270), right(530,130,400,270); const auto page=Document(400,4000);
			const auto both=[&](int offset) {return Image(page,Image(page,background,left,{300.+offset,0}),right,{300.-offset,0});};
			VisualMotionTracker tracker; auto initial=both(0); (void)tracker.Initialize(Frame(initial,1,0)); unsigned wrong=0;
			for(unsigned i=1;i<=4;++i) {auto frame=both(i*16); const auto result=tracker.Process(Frame(frame,i+1,i*.1)); wrong+=result.accepted || std::hypot(result.delta.x,result.delta.y)>.001 || std::hypot(result.total.x,result.total.y)>.001;}
			std::cout<<"IDENTITY_BENCH name=two_equal_targets frames=4 wrong="<<wrong<<" pass="<<(wrong==0)<<'\n';failures+=wrong!=0;
		}
		if (SelectedCase("temporary_occlusion"))
		{
			VisualMotionTracker tracker; auto first=compose(0,0); (void)tracker.Initialize(Frame(first,1,0)); unsigned wrong=0, accepted=0; double held=0;
			for(unsigned i=1;i<=8;++i)
			{
				auto frame=compose(i*12,0); if(i==4) frame(target).setTo(255);
				const auto result=tracker.Process(Frame(frame,i+1,i*.1));
				if(i==4) wrong+=result.accepted || result.total.y!=held || result.delta.x!=0 || result.delta.y!=0;
				else { accepted+=result.accepted; wrong+=!result.accepted || std::hypot(result.total.x,result.total.y+i*12)>2; }
				held=result.total.y;
			}
			std::cout<<"IDENTITY_BENCH name=temporary_occlusion frames=8 accepted="<<accepted<<" wrong="<<wrong<<" pass="<<(wrong==0)<<'\n';failures+=wrong!=0;
		}
		for (const auto contrast : { 1., .18 })
		if (const std::string name = contrast == 1 ? "locked_periodic_new_page" : "locked_periodic_new_page_dark"; SelectedCase(name))
		{
			// 正负例使用相同亮度变换，检查弱纹理不能绕过重复段落身份保护。
			const auto scene = [&](double offset) { auto frame=compose(offset,0); if(contrast!=1) frame.convertTo(frame,CV_8UC1,contrast,3); return frame; };
			unsigned wrong=0;
			for (double jump : { 506., 529., 484. })
			{
				VisualMotionTracker tracker; auto first=scene(0); (void)tracker.Initialize(Frame(first,1,0));
				auto moved=scene(12); const auto locked=tracker.Process(Frame(moved,2,.1));
				auto covered=moved.clone(); covered(target).setTo(contrast == 1 ? 255 : 49); (void)tracker.Process(Frame(covered,3,.2));
				// 正文每22行相似，但行号不同；已无重叠的页面不能以正文别名重连。
				auto newPage=scene(12+jump); const auto rejected=tracker.Process(Frame(newPage,4,.3));
				wrong+=!locked.accepted || rejected.accepted || rejected.delta.x!=0 || rejected.delta.y!=0 ||
					rejected.total.x!=locked.total.x || rejected.total.y!=locked.total.y;
				auto restored=scene(24); const auto recovered=tracker.Process(Frame(restored,5,.4));
				wrong+=!recovered.accepted || std::hypot(recovered.total.x,recovered.total.y+24)>2;
			}
			std::cout<<"IDENTITY_BENCH name="<<name<<" cases=3 wrong="<<wrong<<" pass="<<(wrong==0)<<'\n'; failures+=wrong!=0;
		}
		if (SelectedCase("late_recovery_timeout"))
		{
			VisualMotionTracker tracker; auto first=compose(0,0); (void)tracker.Initialize(Frame(first,1,0));
			auto moved=compose(12,0); const auto locked=tracker.Process(Frame(moved,2,.1));
			auto covered=moved.clone(); covered(target).setTo(255); (void)tracker.Process(Frame(covered,3,.2));
			auto restored=compose(24,0); const auto expired=tracker.Process(Frame(restored,4,1.21));
			// 恢复窗到期的那一帧不提交、进入丢失；之后对上的第一帧只记为待确认，连续第二帧一致才恢复，累计量接着原来的走。
			const auto pending=tracker.Process(Frame(restored,5,1.31));
			auto next=compose(36,0); const auto recovered=tracker.Process(Frame(next,6,1.41));
			const bool pass=locked.accepted && !expired.accepted && expired.state==MotionState::Lost &&
				expired.total.x==locked.total.x && expired.total.y==locked.total.y && expired.delta.x==0 && expired.delta.y==0 &&
				!pending.accepted && pending.state==MotionState::Lost && pending.total.y==locked.total.y &&
				recovered.accepted && recovered.state==MotionState::Tracking && std::hypot(recovered.total.x,recovered.total.y+36)<=2;
			std::cout<<"IDENTITY_BENCH name=late_recovery_timeout pass="<<pass<<'\n'; failures+=!pass;
		}
		if (SelectedCase("locked_target_deformation"))
		{
			unsigned wrong=0;
			for (const auto transform : { std::pair{1.02,0.}, std::pair{1.,1.} })
			{
				VisualMotionTracker tracker; auto first=compose(0,0); (void)tracker.Initialize(Frame(first,1,0));
				auto moved=compose(12,0); const auto locked=tracker.Process(Frame(moved,2,.1));
				auto changed=moved.clone(); cv::Mat deformed;
				const auto matrix=cv::getRotationMatrix2D(cv::Point2f(target.width*.5f,target.height*.5f),transform.second,transform.first);
				cv::warpAffine(moved(target),deformed,matrix,target.size(),cv::INTER_LINEAR,cv::BORDER_REFLECT_101); deformed.copyTo(changed(target));
				const auto result=tracker.Process(Frame(changed,3,.2));
				wrong+=!locked.accepted || result.accepted || result.delta.x!=0 || result.delta.y!=0 ||
					result.total.x!=locked.total.x || result.total.y!=locked.total.y;
			}
			std::cout<<"IDENTITY_BENCH name=locked_target_deformation cases=2 wrong="<<wrong<<" pass="<<(wrong==0)<<'\n'; failures+=wrong!=0;
		}
		return failures;
	}

#ifndef INKEYS_VISUAL_TARGET_BASELINE
	// ---- 第二版场景组：只记录基线成绩，不进入全量门禁；现有28例不经过以下任何函数 ----
	// Text 是逐行不重复的正文；Repeating 是现有 28 例用的正文（12 句循环，相隔 12 行的两行只有行号不同）。
	// Twin：逐行不重复的正文里有两段完全相同（第二段是第一段的拷贝），用来考察丢失后回到其中一段时会不会按另一段接上。
	enum class V2Document { Text, Sparse, Periodic, Ruled, Repeating, Twin };
	constexpr int TwinTop = 190, TwinHeight = 300, TwinOffset = 480;
	int v2Violations = 0;
	enum V2Overlay : unsigned { VideoFixed = 1, VideoContent = 2, FixedElements = 4 };
	struct V2Scene
	{
		std::string name; cv::Rect pane; std::vector<Sample> samples;
		V2Document document = V2Document::Text; unsigned overlay = 0;
		cv::Rect region{};        // 真实滚动区域，空表示整个窗格
		std::size_t mark = 0;     // 非零时另行统计该帧起的成绩（极快滚动后的返回点）
		int documentHeight = 0;   // 0表示沿用 pane.height * 14 + 200
	};
	std::uint32_t Mix(std::uint32_t value)
	{
		value ^= value >> 16; value *= 0x7feb352dU; value ^= value >> 15; value *= 0x846ca68bU; return value ^ (value >> 16);
	}
	void Video(cv::Mat region, std::uint32_t frame)
	{
		// 固定种子的6像素块噪声：每帧横向平移5像素，每4帧整体换一批，模拟既有运动又有切换的视频区。
		for (int y = 0; y < region.rows; ++y) for (int x = 0; x < region.cols; ++x)
			region.at<std::uint8_t>(y, x) = static_cast<std::uint8_t>(40 + Mix(((x + 5 * frame) / 6) * 73856093U ^
				static_cast<std::uint32_t>(y / 6) * 19349663U ^ (frame / 4) * 83492791U) % 176);
	}
	cv::Mat UniqueDocument(int width, int height)
	{
		// 每行由固定种子的哈希从词表里取词，行与行不重复：没有重叠的两页不会因为正文循环而对得上。
		cv::Mat image(height, width, CV_8UC1, cv::Scalar(255));
		const char* words[] = { "river", "window", "paper", "seven", "garden", "method", "table", "light", "copy", "north", "result", "small",
			"chapter", "open", "measure", "path", "library", "note", "early", "second", "final", "title", "lake", "example", "record", "plain",
			"change", "keep", "read", "next", "page", "ordinary" };
		for (int row = 0, y = 19; y < height - 8; ++row, y += 23)
		{
			std::string text = std::to_string(row + 1) + ".";
			for (std::uint32_t word = 0; word < 7; ++word) text += std::string(" ") + words[Mix(static_cast<std::uint32_t>(row) * 2654435761U + word * 40503U) % 32];
			cv::putText(image, text, { 10, y }, cv::FONT_HERSHEY_SIMPLEX, .42, cv::Scalar(25), 1, cv::LINE_AA);
		}
		return image;
	}
	cv::Mat SparseDocument(int width, int height)
	{
		// 大面积白底，每隔约300像素只有一小簇2–4行短文字，列位置逐簇错开。
		cv::Mat image(height, width, CV_8UC1, cv::Scalar(255));
		const char* phrases[] = { "Chapter", "Summary of results", "Note:", "See the table below.", "Appendix", "Figure caption text" };
		for (int cluster = 0, y = 60; y < height - 100; ++cluster, y += 300)
			for (int line = 0, lines = 2 + cluster % 3; line < lines; ++line)
				cv::putText(image, std::string(phrases[(cluster * 5 + line) % 6]) + " " + std::to_string(cluster * 4 + line + 1),
					{ 20 + (cluster * 197) % std::max(1, width - 260), y + line * 23 }, cv::FONT_HERSHEY_SIMPLEX, .42, cv::Scalar(25), 1, cv::LINE_AA);
		return image;
	}
	cv::Mat RuledDocument(int width, int height)
	{
		// 等距行线加稀疏的不重复短词：周期结构占绝大多数，只有少量唯一线索。
		cv::Mat image(height, width, CV_8UC1, cv::Scalar(255));
		for (int y = 12; y < height; y += 24) cv::line(image, { 0, y }, { width - 1, y }, cv::Scalar(170));
		for (int word = 0, y = 55; y < height - 20; ++word, y += 240)
			cv::putText(image, "Entry " + std::to_string(word * 37 + 11), { 16 + (word * 131) % std::max(1, width - 140), y },
				cv::FONT_HERSHEY_SIMPLEX, .42, cv::Scalar(25), 1, cv::LINE_AA);
		return image;
	}
	cv::Rect FixedRegion(cv::Rect pane) { return { pane.x + 110, pane.y + 44, pane.width - 110, pane.height - 44 }; }
	void DrawFixedElements(cv::Mat& image, cv::Rect pane)
	{
		// 吸顶条、侧栏和三个悬浮块都固定在屏幕坐标上，盖住其下滚动的正文。
		const cv::Rect header(pane.x, pane.y, pane.width, 44), side(pane.x, pane.y + 44, 110, pane.height - 44);
		const cv::Rect toast(pane.x + pane.width / 2 - 60, pane.y + 60, 220, 36), button(pane.br().x - 116, pane.br().y - 60, 96, 40);
		const cv::Rect badge(pane.br().x - 68, pane.y + pane.height / 2 - 24, 48, 48);
		image(header).setTo(240); image(side).setTo(232); image(toast).setTo(90); image(button).setTo(60); image(badge).setTo(150);
		cv::putText(image, "Title   Search   Share   Settings", { header.x + 12, header.y + 28 }, cv::FONT_HERSHEY_SIMPLEX, .5, cv::Scalar(30), 1, cv::LINE_AA);
		for (int row = 0, y = side.y + 22; y < side.br().y - 6; ++row, y += 26)
			cv::putText(image, "Item " + std::to_string(row + 1), { side.x + 10, y }, cv::FONT_HERSHEY_SIMPLEX, .4, cv::Scalar(50), 1, cv::LINE_AA);
		cv::putText(image, "Saved to drafts", { toast.x + 14, toast.y + 24 }, cv::FONT_HERSHEY_SIMPLEX, .45, cv::Scalar(245), 1, cv::LINE_AA);
		cv::putText(image, "Top", { button.x + 30, button.y + 26 }, cv::FONT_HERSHEY_SIMPLEX, .5, cv::Scalar(245), 1, cv::LINE_AA);
		cv::putText(image, "?", { badge.x + 16, badge.y + 32 }, cv::FONT_HERSHEY_SIMPLEX, .7, cv::Scalar(20), 2, cv::LINE_AA);
	}
	cv::Mat ImageV2(const V2Scene& scene, cv::Mat& document, const cv::Mat& background, const Sample& sample, std::uint32_t frame)
	{
		// 随内容的视频画在正文坐标里，随相机一起移动；固定视频与固定元素在取出窗格后按屏幕坐标覆盖。
		if (scene.overlay & VideoContent)
			for (int y = 400; y + 180 < document.rows; y += 620) Video(document(cv::Rect(document.cols / 2 - 20, y, 280, 180)), frame);
		auto image = Image(document, background, scene.pane, sample);
		if (scene.overlay & VideoFixed) Video(image(cv::Rect(scene.pane.br().x - 300, scene.pane.y + 40, 260, 170)), frame);
		if (scene.overlay & FixedElements) DrawFixedElements(image, scene.pane);
		return image;
	}
	int RunScene(const V2Scene& scene)
	{
		if (!SelectedCase(scene.name)) return 0;
		// 放大倍数只用于量原尺寸耗时：960×540 的场景三次插值放大并转成产品实际使用的 BGRA。
		static const int scale = std::clamp(std::atoi(Environment("INKEYS_TARGET_SCALE").c_str()), 1, 3);
		const auto background = Background();
		const int documentHeight = scene.documentHeight ? scene.documentHeight : scene.pane.height * 14 + 200;
		auto document = scene.document == V2Document::Sparse ? SparseDocument(scene.pane.width, documentHeight) :
			scene.document == V2Document::Ruled ? RuledDocument(scene.pane.width, documentHeight) :
			scene.document == V2Document::Text || scene.document == V2Document::Twin ? UniqueDocument(scene.pane.width, documentHeight) :
			Document(scene.pane.width, documentHeight, scene.document == V2Document::Periodic);
		if (scene.document == V2Document::Twin)
			document(cv::Rect(0, TwinTop, document.cols, TwinHeight)).clone().copyTo(document(cv::Rect(0, TwinTop + TwinOffset, document.cols, TwinHeight)));
		const cv::Rect region = scene.region.empty() ? scene.pane : scene.region;
		std::uint64_t hash = 1469598103934665603ULL;
		cv::Mat input;
		const auto frame = [&](std::size_t index) -> MotionFrame {
			auto image = ImageV2(scene, document, background, scene.samples[index], static_cast<std::uint32_t>(index));
			// 指纹取放大前的画面，证明输入可由固定种子复现；不参与任何判断。
			for (int y = 0; y < image.rows; ++y) for (int x = 0; x < image.cols; ++x)
			{ hash ^= image.at<std::uint8_t>(y, x); hash *= 1099511628211ULL; }
			if (scale == 1) input = image;
			else { cv::resize(image, image, {}, scale, scale, cv::INTER_CUBIC); cv::cvtColor(image, input, cv::COLOR_GRAY2BGRA); }
			return { { input.ptr<std::uint8_t>(), input.step[0] * input.rows, input.step[0], input.cols, input.rows,
				scale == 1 ? MotionPixelFormat::Gray8 : MotionPixelFormat::Bgra32 }, scene.samples[index].time, index + 1, true };
		};
		VisualMotionTracker tracker;
		auto debug = std::make_unique<TrackerDebugSnapshot>();
		const auto initial = tracker.Initialize(frame(0));
		int correct = 0, accepted = 0, wrong = 0, held = 0, maxHeld = 0, paused = 0, markFrames = 0, markCorrect = 0, lost = 0, markFirst = 0;
		std::vector<double> allErrors, acceptedErrors, durations, supportRatio, supportIou, priorDurations, otherDurations;
		int fallbacks = 0;
		std::array<int, 64> rejects{};
		std::array<double, 6> stages{};
		double lastCorrect = scene.samples.front().time, maxGap = 0, finalError = 0;
		std::string firstFailure;
		MotionState endState = initial.state;
		// 标准答案的起点。还没有锁定过目标的会话丢失后，Tracker 以当时的画面为参考重新开始发现，累计量保持不变：
		// 在那之前内容移动了多少没有人知道，之后的位移从新参考算起。标准答案的起点随之改到那一帧。
		double originCamera = scene.samples.front().camera, originTotal = 0;
		MotionVector heldTotal{};
		bool rebaseMoved = false;
		for (std::size_t i = 1; i < scene.samples.size(); ++i)
		{
			const auto current = frame(i);
			const auto begin = std::chrono::steady_clock::now();
			const auto result = tracker.Process(current, debug.get());
			durations.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
#ifndef INKEYS_VISUAL_TARGET_OLD_TRACKER
			// 有先验的帧与其余帧分开统计耗时；对比旧 Tracker 的构建里没有这两个字段。
			(result.statistics.usedPrior ? priorDurations : otherDurations).push_back(durations.back());
			fallbacks += result.statistics.priorFallback;
#endif
#ifndef INKEYS_VISUAL_TARGET_OLD_TRACKER
			if (endState == MotionState::Lost && result.state == MotionState::Tracking && !result.accepted && result.reason == MotionReason::AwaitingMotion)
			{
				// 起点取上一帧的累计量，不取这一帧的输出；这一帧的累计量必须原封不动，单独核对。
				rebaseMoved = rebaseMoved || result.total.x != heldTotal.x || result.total.y != heldTotal.y;
				originCamera = scene.samples[i].camera; originTotal = heldTotal.y;
			}
#endif
			heldTotal = result.total;
			// 标准答案只来自场景给定的绝对相机位置；误差换回 960×540 下的像素。
			const double expected = originTotal + (originCamera - scene.samples[i].camera) * scale;
			const double error = std::hypot(result.total.x, result.total.y - expected) / scale;
			allErrors.push_back(error); finalError = error; endState = result.state;
			if (Detailed()) std::cout << "TARGET_FRAME name=" << scene.name << " sequence=" << i + 1 << " time=" << scene.samples[i].time
				<< " expected=" << expected << " total=" << result.total.x << ',' << result.total.y << " accepted=" << result.accepted
				<< " reason=" << MotionReasonName(result.reason) << " phase=" << MotionTargetPhaseName(result.statistics.targetPhase)
				<< " check=" << TrackerDebugCheckName(debug->firstFailure) << " primary=" << MotionReasonName(result.statistics.primaryReason)
				<< " templates=" << result.statistics.templateCount << " matched=" << result.statistics.matchedTemplates
				<< " independent=" << result.statistics.independentBlocks << " verified=" << result.statistics.verifiedBlocks << '/' << result.statistics.expectedBlocks
				<< " identity=" << result.statistics.identityTiles << '/' << result.statistics.identityContradictions << " margin=" << result.statistics.ambiguityMargin
				<< " keyframe=" << result.statistics.usedKeyframe << " reference=" << result.statistics.referenceSequence << " process_ms=" << durations.back() << '\n';
			if (result.accepted) { ++accepted; acceptedErrors.push_back(error); if (error > 5) ++wrong; }
			else ++rejects[std::min<std::size_t>(static_cast<std::size_t>(result.reason), rejects.size() - 1)];
			const bool tracked = error <= 2 && (result.accepted || scene.samples[i].camera == scene.samples[i - 1].camera);
			if (tracked) { ++correct; held = 0; lastCorrect = scene.samples[i].time; }
			else { ++held; maxHeld = std::max(maxHeld, held); maxGap = std::max(maxGap, scene.samples[i].time - lastCorrect); }
			// 首次恢复只认“已接受且正确”的帧：相机静止时累计量恰好等于丢失前的值，被拒绝的帧也会显得正确。
			if (scene.mark && i >= scene.mark) { ++markFrames; markCorrect += tracked; if (tracked && result.accepted && !markFirst) markFirst = markFrames; }
			paused += result.state == MotionState::Paused;
#ifndef INKEYS_VISUAL_TARGET_OLD_TRACKER
			lost += result.state == MotionState::Lost;
#endif
			if (!tracked && firstFailure.empty()) firstFailure = std::to_string(i + 1) + ":" + MotionReasonName(result.reason);
#ifdef INKEYS_VISUAL_TARGET_OLD_TRACKER
			const auto& reported = debug->targetSupport;
#else
			// 新 Tracker 另外报告滚动区域的估计；旧 Tracker 只有目标范围。
			const auto& reported = debug->targetRegion.valid ? debug->targetRegion : debug->targetSupport;
#endif
			if (result.accepted && reported.valid && debug->scaleX > 0 && debug->scaleY > 0)
			{
				// 报告的范围是处理图像素，先还原到输入、再换回 960×540，与真实滚动区域比面积和交并比。
				const auto& support = reported;
				const double left = support.minX / debug->scaleX / scale, right = support.maxX / debug->scaleX / scale;
				const double top = support.minY / debug->scaleY / scale, bottom = support.maxY / debug->scaleY / scale;
				const double area = std::max(0., right - left) * std::max(0., bottom - top);
				const double overlap = std::max(0., std::min<double>(right, region.br().x) - std::max<double>(left, region.x)) *
					std::max(0., std::min<double>(bottom, region.br().y) - std::max<double>(top, region.y));
				supportRatio.push_back(area / region.area()); supportIou.push_back(overlap / (area + region.area() - overlap));
			}
			const auto& statistics = result.statistics;
			const double values[] = { statistics.preprocessMs, statistics.coarseMatchMs, statistics.verificationMs,
				statistics.opticalFlowMs, statistics.fitMs, statistics.refillMs };
			for (std::size_t stage = 0; stage < stages.size(); ++stage) stages[stage] += values[stage];
		}
		const auto count = scene.samples.size() - 1;
		const double rate = static_cast<double>(correct) / count;
		const double maxAccepted = acceptedErrors.empty() ? 0 : *std::max_element(acceptedErrors.begin(), acceptedErrors.end());
		// 判定条件与现有定向集相同，仅供对照；本组不以它决定退出码。
		const bool passed = initial.accepted && rate >= .95 && wrong == 0 && paused == 0 &&
			Quantile(acceptedErrors, .95) <= 2 && maxAccepted <= 5 && finalError <= 3 && maxHeld <= 2 && maxGap <= .350001;
		std::cout << std::setprecision(10) << "TARGET_BENCH name=" << scene.name << " frames=" << count
			<< " initialized=" << initial.accepted << " accepted=" << accepted << " correct=" << correct
			<< " wrong=" << wrong << " paused=" << paused << " all_p95=" << Quantile(allErrors, .95)
			<< " accepted_p95=" << Quantile(acceptedErrors, .95) << " accepted_max=" << maxAccepted
			<< " final_error=" << finalError << " max_held=" << maxHeld << " max_gap_s=" << maxGap
			<< " process_p50_ms=" << Quantile(durations, .5) << " process_p95_ms=" << Quantile(durations, .95)
			<< " pixel_fnv64=" << hash << " first=" << firstFailure << " pass=" << passed << '\n';
		std::cout << "TARGET_V2 name=" << scene.name << " scale=" << scale << " end_state=" << (endState == MotionState::Paused ? "paused" : endState == MotionState::Tracking ? "tracking" : "lost")
			<< " lost_frames=" << lost << " mark_frames=" << markFrames << " mark_correct=" << markCorrect << " mark_first=" << markFirst << " support_frames=" << supportRatio.size()
			<< " support_ratio_p50=" << Quantile(supportRatio, .5) << " support_iou_p50=" << Quantile(supportIou, .5) << " rejects=";
		bool any = false;
		for (std::size_t reason = 0; reason < rejects.size(); ++reason) if (rejects[reason])
		{ std::cout << (any ? "," : "") << MotionReasonName(static_cast<MotionReason>(reason)) << ':' << rejects[reason]; any = true; }
		const char* stageNames[] = { "preprocess", "coarse", "verify", "flow", "fit", "refill" };
		std::cout << (any ? "" : "-") << " stage_mean_ms=";
		for (std::size_t stage = 0; stage < stages.size(); ++stage)
			std::cout << (stage ? "," : "") << stageNames[stage] << ':' << stages[stage] / count;
		std::cout << " prior_frames=" << priorDurations.size() << " prior_fallbacks=" << fallbacks
			<< " prior_p50_ms=" << Quantile(priorDurations, .5) << " prior_p95_ms=" << Quantile(priorDurations, .95)
			<< " other_p50_ms=" << Quantile(otherDurations, .5) << '\n';
		// 必须成立的几条（决定本组退出码）：除循环正文外不得有错误提交；极快滚动后返回的两类场景须在返回后三帧内恢复，结束时处于跟踪。
		const bool mustNotBeWrong = scene.document != V2Document::Repeating;
		const bool mustRecover = scene.mark && scene.document == V2Document::Text;
		// 两段相同内容：停在相同段落里时保持丢失，滚出去之后必须恢复。
		const bool mustRecoverLate = scene.mark && scene.document == V2Document::Twin;
		const bool violated = (mustNotBeWrong && wrong > 0) || rebaseMoved
			|| (mustRecover && !(markFirst >= 1 && markFirst <= 3 && endState == MotionState::Tracking))
			|| (mustRecoverLate && !(markFirst >= 1 && endState == MotionState::Tracking));
		if (violated) { ++v2Violations; std::cout << "TARGET_V2_VIOLATION name=" << scene.name << " wrong=" << wrong << " mark_first=" << markFirst << '\n'; }
		return passed ? 0 : 1;
	}
	std::vector<Sample> Steps(double hz, std::initializer_list<std::pair<int, double>> segments, bool integer = true)
	{
		// 真实应用多按整数像素滚动，默认把相机取整；integer 为 false 时保留亚像素相机，用于小步场景。
		std::vector<Sample> result{ { 120, 0 } };
		double camera = 120;
		for (const auto& [frames, step] : segments) for (int i = 0; i < frames; ++i)
		{
			camera += step;
			result.push_back({ integer ? std::round(camera) : camera, result.size() / hz });
		}
		return result;
	}
	V2Scene FastReturn(cv::Rect pane, double hz, V2Document document = V2Document::Text)
	{
		// 慢滚 → 2秒内每帧都与上一帧、也与起跳点没有重叠 → 回到起跳点停留 → 继续慢滚。
		const double slow = 120 / hz;
		auto samples = Steps(hz, { { static_cast<int>(hz * .6), slow } });
		const double origin = samples.back().camera;
		const int stride = static_cast<int>(pane.height * 1.3);
		for (int i = 0, fast = static_cast<int>(hz * 2); i < fast; ++i)
			samples.push_back({ origin + 2000 + (i * stride) % 9000, samples.size() / hz });
		const std::size_t mark = samples.size();
		for (int i = 0, still = static_cast<int>(hz * .3); i < still; ++i) samples.push_back({ origin, samples.size() / hz });
		double camera = origin;
		for (int i = 0, frames = static_cast<int>(hz * 1.5); i < frames; ++i)
		{ camera += slow; samples.push_back({ std::round(camera), samples.size() / hz }); }
		return { std::string(document == V2Document::Repeating ? "v2_fast_return_repeating_hz" : "v2_fast_return_hz") + std::to_string(static_cast<int>(hz)),
			pane, std::move(samples), document, 0, {}, mark, 11800 };
	}
	V2Scene KeyframeReturn(cv::Rect pane, double hz, V2Document document = V2Document::Text)
	{
		// 慢滚出将近两个视口（沿途留下几张关键帧）→ 2秒极快滚动 → 回到途中较早的一处而不是丢失点，那里与最后可信参考帧没有重叠，
		// 只能靠沿途的关键帧对上 → 停留 → 继续慢滚。
		// Twin：慢滚的终点与返回点恰好相隔两段相同内容的间距，两处画面完全一样。最后可信参考帧会按错的那一段对上，
		// 沿途的关键帧给出的才是对的位置；两者冲突时应当保持丢失，不能提交。
		const double slow = 160 / hz;
		const bool twin = document == V2Document::Twin;
		auto samples = Steps(hz, { { static_cast<int>(hz * (twin ? (TwinOffset + 80) / 160. : 3)), slow } });
		const double origin = samples.back().camera, earlier = samples.front().camera + 80;
		const int stride = static_cast<int>(pane.height * 1.3);
		for (int i = 0, fast = static_cast<int>(hz * 2); i < fast; ++i)
			samples.push_back({ origin + 2000 + (i * stride) % 8000, samples.size() / hz });
		const std::size_t mark = samples.size();
		for (int i = 0, still = static_cast<int>(hz * .3); i < still; ++i) samples.push_back({ earlier, samples.size() / hz });
		double camera = earlier;
		for (int i = 0, frames = static_cast<int>(hz * 1.5); i < frames; ++i)
		{ camera += slow; samples.push_back({ std::round(camera), samples.size() / hz }); }
		return { std::string(twin ? "v2_twin_return_hz" : "v2_keyframe_return_hz") + std::to_string(static_cast<int>(hz)), pane, std::move(samples), document, 0, {}, mark, 11800 };
	}
	std::vector<V2Scene> V2Scenes()
	{
		const cv::Rect half(Width / 4, Height / 4, Width / 2, Height / 2), mid(120, 60, 720, 420), wide(80, 40, 800, 460);
		// 往返一趟再静止三分之一秒；速度单位为每秒像素。
		const auto path = [](double hz, double speed, double seconds, bool integer = true) {
			const int frames = static_cast<int>(hz * seconds);
			return Steps(hz, { { frames, speed / hz }, { frames, -speed / hz }, { static_cast<int>(hz / 3), 0. } }, integer);
		};
		std::vector<V2Scene> scenes;
		for (double hz : { 10., 60. })
		{
			const std::string suffix = "_hz" + std::to_string(static_cast<int>(hz));
			scenes.push_back({ "v2_sparse_white" + suffix, wide, path(hz, 240, 1.5), V2Document::Sparse });
			scenes.push_back({ "v2_video_fixed" + suffix, mid, path(hz, 210, 1.5), V2Document::Text, VideoFixed });
			scenes.push_back({ "v2_video_content" + suffix, mid, path(hz, 210, 1.5), V2Document::Text, VideoContent });
			scenes.push_back({ "v2_fixed_many" + suffix, mid, path(hz, 210, 1.5), V2Document::Text, FixedElements, FixedRegion(mid) });
		}
		scenes.push_back(FastReturn(half, 20));
		scenes.push_back(FastReturn(half, 60));
		// 重复正文上的极快滚动：没有重叠的两页也能按循环的句子对上，只有行号不同。单独列出，用来记录这类内容上的限制。
		scenes.push_back(FastReturn(half, 20, V2Document::Repeating));
		scenes.push_back(KeyframeReturn(half, 20));
		scenes.push_back(KeyframeReturn(half, 60));
		scenes.push_back(KeyframeReturn(half, 20, V2Document::Twin));
		// 60 Hz 三档速度：每秒 0.25、1、3 个视口，相机取整。
		for (double speed : { .25, 1., 3. })
			scenes.push_back({ "v2_hz60_speed" + std::to_string(static_cast<int>(speed * 100)), half, path(60, half.height * speed, 1.5) });
		scenes.push_back({ "v2_hz60_subpixel", half, path(60, 15, 2, false) });
		// 惯性滑动：每帧步长从20像素按指数衰减，再反向一次。
		std::vector<Sample> flick{ { 120, 0 } };
		double camera = 120;
		for (double direction : { 1., -1. }) for (int i = 0; i < 100; ++i)
		{ camera += direction * 20 * std::exp(-i / 25.); flick.push_back({ std::round(camera), flick.size() / 60. }); }
		scenes.push_back({ "v2_hz60_flick", half, std::move(flick) });
		scenes.push_back({ "v2_hz60_periodic", half, path(60, 120, 1), V2Document::Periodic });
		scenes.push_back({ "v2_hz60_ruled", half, path(60, 120, 1), V2Document::Ruled });
		return scenes;
	}
#endif

}

int RunVisualTargetV2Tests()
{
#ifdef INKEYS_VISUAL_TARGET_BASELINE
	return 2;
#else
	casesRun = 0; v2Violations = 0;
	int unmet = 0;
	for (const auto& scene : V2Scenes()) unmet += RunScene(scene);
	std::cout << "TARGET_V2_SUMMARY cases=" << casesRun << " unmet=" << unmet << " violations=" << v2Violations << '\n';
	// unmet 按现有定向集的全部条件统计，其中一部分场景预期不达标，只作记录；退出码只看必须成立的那几条。
	return casesRun == 0 ? 2 : v2Violations ? 1 : 0;
#endif
}

int RunVisualTargetTests()
{
	casesRun = 0;
	int failures = 0;
	for (int divisor : { 2, 4 })
	{
		const cv::Rect pane(Width / 4, Height / 4, Width / divisor, Height / divisor);
		for (double hz : { 6., 10., 20. }) for (double speed : { .25, .5, 1. })
			failures += RunCase("text_d" + std::to_string(divisor) + "_hz" + std::to_string(static_cast<int>(hz)) +
				"_speed" + std::to_string(static_cast<int>(speed * 100)), pane, Natural(pane.height, speed, hz));
	}
	const cv::Rect pane(Width / 4, Height / 4, Width / 2, Height / 2);
	std::vector<Sample> longPath{ { 120, 0 } };
	for (int i = 1; i <= 40; ++i) longPath.push_back({ 120. + i * pane.height / 4., i / 10. });
	for (int i = 1; i <= 40; ++i) longPath.push_back({ 120. + (40 - i) * pane.height / 4., (40 + i) / 10. });
	failures += RunCase("text_ten_viewports_return", pane, longPath);
	// 35%视口单步单列为丢帧压力，不混入常规速度矩阵。
	failures += RunCase("text_dropped_frame_35percent", pane, Natural(pane.height, 2.1, 6));
	failures += RunCase("periodic_ambiguous", pane, { { 120, 0 }, { 143, .15 }, { 166, .30 }, { 189, .45 } }, false, true);
	failures += IdentityCases();
	std::cout << "TARGET_BENCH_SUMMARY cases=" << casesRun << " failures=" << failures << '\n';
	return casesRun == 0 ? 2 : failures ? 1 : 0;
}

#ifdef INKEYS_VISUAL_TARGET_STANDALONE
int main(int argc, char** argv) { return argc == 2 && std::string(argv[1]) == "v2" ? RunVisualTargetV2Tests() : RunVisualTargetTests(); }
#endif
