r3 的触觉项已关闭。主栏和翻页窗口都在路由前调用观察器，`wParam` 或 `POINTER_INFO` 带取消标志时，即使查询仍有效，也会 Hard 撤销该 pointer 的凭据，包括已激活凭据。接受范围说明，`DecodePointer` 的两个既有路由缺口可留作后续。

还有一项阻塞。翻页窗口检测到桌面失效后，把它转成 `WM_CANCELMODE`，后续只走 `RevokePending`。方向键按下时就能激活凭据，因此桌面失效后该凭据仍可能播放，违反 §10.6 对桌面失效的 Hard 要求。[PageControl.cpp:3677](D:/Project/Inkeys/Repo/Inkeys/Inkeys/Inkeys/UI/PageControl/PageControl.cpp:3677)

`git diff --check` 通过。构建和三项测试通过由 Claude 报告，本轮仅做了静态复核。

E3 approved — no
