# 执行与验证计划

## 本轮实施与验证记录

- 白板的 DComp 容器、手动合成内容及调试框均按 ShapeEditor → Cursor → Controls 遍历。层索引、纹理归属和提交逻辑保留原映射。
- 脏区范围由各层变化的并集决定。改动集中在 DrawIntersecting 对每个区域的相交块排序，保留原矩形合并和缓冲累计规则。
- Debug | ARM64 完整解决方案构建成功，58 个警告，0 个错误。InkeysHeadlessTests.exe --no-window 退出码 0。新增无窗口用例覆盖三层顺序、已提交版本、半透明控件局部重画、光标移动及延迟隐藏。
- 已补充 --draw3-layers-test 的手动像素和 DComp 挂接检查，该入口会创建窗口，本轮未运行。真实白板窗口、交换链轮换与设备恢复后的视觉效果仍待实机验证。

## 进入实现前

- [x] 取得本次规划摘要的实施确认，核对当前任务及工作区差异，校验 Trellis 上下文。记录既有修改。仅在确认后进入 in_progress。

## 实现顺序

1. [x] 在 InkeysHeadlessTests/draw3_environment_tests.cpp:754 附近补三层相交、桌面对照和旧位置恢复用例。在 draw3_composition_clock_tests.cpp:64 附近覆盖控件局部变化、裁剪和已提交版本。用独立写明的期望顺序和裁剪结果判定。
2. [x] 在 Draw3.PresentationLayers.h 分离显示顺序与层索引，接入 Draw3.TransparentPresentation.cpp 的 DComp 建树和手动脏区遍历。保留槽位、层内块顺序和提交原子性。
3. [ ] 核对 AddChangedBounds、DrawIntersecting、调试框和两种手动后端。对比局部更新与全量参考结果，修正缺失或过宽的损伤。涵盖光标穿过静止面板边缘、面板移走露出静止光标、半透明叠加、拒收后再移动及连续三帧 flip 轮换。
4. [ ] 复核 Draw3.TransparentPresentation.cpp:6415、6714–6726、6766 的像素和挂树探针。白板分别验证容器兄弟关系、块所属容器及重建顺序。按层身份核对纹理，区分挂接与光栅执行顺序。保留桌面原期望。核对系统箭头、命中、形状编辑与选择态。
5. [x] 更新设计中列出的三处现行规范，检查差异与原编码、换行。两条合成路径共同验收，发生回归时按设计成对回退。

## 验证

- 在同一 PowerShell 调用内按仓库规则保存有效 Path，执行 `Remove-Item Env:PATH -ErrorAction SilentlyContinue`，必要时恢复有效搜索路径，设置 `$env:MSBUILDDISABLENODEREUSE = '1'`。从本机 VS 安装定位 ARM64 原生 MSBuild 到 $msbuild，构建至少允许 5 分钟。
- 运行 `& $msbuild .\InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64`。核对退出码和关键输出，成功后执行 `.\Build\ARM64\Debug\InkeysHeadlessTests.exe --no-window`。
- 运行 `git diff --check`、`git diff --stat` 和 `git status --short`。逐项记录已验证与未覆盖的后端。无窗口测试可验证顺序、损伤和提交逻辑，不能证明实际 DComp 树或交换链的显示效果。涉及创建窗口的呈现自检及 GUI 实测须另获明确授权。
