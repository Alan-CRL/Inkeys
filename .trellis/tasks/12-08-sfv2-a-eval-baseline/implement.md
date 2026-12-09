# A：执行计划

## 步骤

1. 读 `visual_target_tests.cpp` 全文和 `animation_tests.cpp` 的命令行分发，确认新增入口的写法与现有一致。
2. 加场景生成：白文档、视频纹理（固定与随内容）、固定元素叠加。现有 28 例的调用路径不变。
3. 加相机序列：极快滚动后返回、60 Hz 三档速度、0.25 像素小步、周期内容小步。
4. 加第二版场景组的入口函数和 `--visual-target-v2-only` 分发。
5. 构建完整解决方案（Debug | ARM64）。
6. 跑 `--visual-target-only`，核对 28 例结果与改动前一致。
7. 跑 `--visual-target-v2-only`，收集每场景成绩。
8. 写独立 /O2 构建脚本，量 960×540 与 2880×1808 两组分阶段耗时。
9. 写 `research/baseline.md`。
10. 自查：`git diff --stat` 只含测试文件和任务目录；改动文件保持 BOM 与 CRLF。

## 验证命令

```
InkeysHeadlessTests.exe --visual-target-only
InkeysHeadlessTests.exe --visual-target-v2-only
InkeysHeadlessTests.exe --visual-target-v2-only extra     （应返回 2，无输出）
```

全量 `--no-window` 在本任务收尾时跑一次，确认用例集合没有变化。

## 审查要点

- 标准答案是否完全独立于 Tracker 输出。
- 新增参数是否影响了现有 28 例的像素（现有夹具有整帧指纹，可以直接比对）。
- 耗时数字是否来自 /O2 且无并行负载。

## 完成后

向用户报告基线，并据此提议帧率、延迟、计算量的验收数字（父任务 `implement.md` 的第 4 道门）。
