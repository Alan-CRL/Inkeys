# 设计：自绘光标跟随预测尖端

## 1. 取点规则

新增一个只读辅助（`Draw3.DrawingController.cpp` 内）：

```
// 本帧笔迹可见末端；没有活动预测（未开启、橡皮、已结束、等待接续）时返回空，调用方沿用输入最后点。
std::optional<DirectX::XMFLOAT2> LiveCursorTip(const RuntimeStroke& runtime)
```

- `runtime.ended || runtime.awaitingReconnect || runtime.palmObservationOnly` → 空。
- `stroke.predictionMode == Disabled`（橡皮恒为 Disabled）→ 空。
- 普通笔划：`predictedPoints` 非空取其最后一点；否则 `realPoints` 非空取最后一点；都为空 → 空。
- 激光：本帧实际画出的点列末端（`l0DrawPoints` 末点，含预测）；为空 → 空。
- 形状工具不在范围内（形状有自己的端点显示）。

“开启预测但本帧没有预测点”时取最后真实点而不是原始输入，保证光标始终落在可见笔迹末端，不在两种来源之间来回跳。

## 2. 接入点（`buildDrawingCursorVisuals`）

- 主指针：`ResolvePrimaryDrawingCursorVisual` 返回后，若 `primaryRuntime` 存在、样本 `inContact`、工具不是橡皮，且 `LiveCursorTip` 有值，则覆盖 `primary.x/y`。光标外观、可见性判定不动。
- 主指针激光点：`ResolveLaserDrawingCursorVisual` 返回后同样覆盖位置。
- 触摸软/硬笔圆点、触摸激光点：把 `snapshot.position` 换成 `LiveCursorTip(*runtime)`（有值时）。
- 触摸橡皮：不改（无预测，规则 2 即现状）。
- 光标诊断（`visual index=… x y`）沿用，另在 `runtime` 行补记可见末端坐标，便于实机核对。

## 3. 不变的部分

- 光标层提交节奏（随画布帧提交最新位置）、容量策略、脏区与平移规划。
- 悬停、系统光标、控件区、移动模式的呈现策略。
- 预测本身（模型、门禁、停笔收敛）。

## 4. 风险

- 预测段在停笔收敛时会被门禁收短，光标随之回缩，这是可见笔迹的真实变化。
- 抬笔瞬间预测段被丢弃，光标回到输入位置；与笔迹同帧，不应出现单独跳动。
