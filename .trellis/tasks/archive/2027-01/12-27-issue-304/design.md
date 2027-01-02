# 设计

## 边界
所有工具的物理 Move/Up 已汇聚到 `UpdateRuntimeContactModel`。在此处理空档，断触接续改为经过同一函数。Pen/HardPen 自由书写仍由 `ResolvePenModelInputTime` 在调用前处理，本函数对其原样透传。

## 时间轴合同
- 适用范围是 Pen/HardPen 自由书写之外的全部工具，以及已转成图形的笔。Pen/HardPen 自由书写期间 `lastModelInputTime` 仍是模型时间。
- 适用范围内，`lastModelInputTime`、`lastAcceptedModelInputTime`、`realPoints[].time`、橡皮尺寸区间、激光稳定前缀一律使用真实时间。
- 模型时间 = 真实时间 − `stroke.modelTimeOffset`。距上次成功输入的空档超出单次预算时，本次只给模型 `kPenLongStopSeconds`（0.25 秒），其余计入偏移；偏移只在 Update 成功后提交。
- Update 的新增输出立即加回偏移。Predict 的输出仍是模型时间，由既有 `RebuildPredictedPoints` 加偏移。
- 步数按库内相同方式计算（间隔转 float、乘采样率、向上取整），大于上限才压缩，库能接受的停顿一律保持原值。触摸橡皮既有的“上限减 2”不变。

## 特殊路径
- **触摸笔速/手掌橡皮**：先执行既有重新定锚。模型在真实时间上重启，偏移须清零。
- **停住纠正成图形**：普通笔的 `lastModelInputTime` 是模型时间，转换时换算成真实时间；已接受时刻取最近一次成功建模结果，不取可能失败的尝试时刻；它是模型时钟在当前偏移下的坐标，不用作物理事件时刻；之后按图形走本合同。图形只用末点位置，不回写输出时间，避免运动采集重复加偏移。
- **合成收尾**（切工具、页边界）：已是图形的普通笔不得再用普通笔时间解析。
- **断触接续**：接续判据比较预测时间与抬笔时间，非普通笔须先换算到模型时间。

## 取舍
- 不用 Reset 重新定锚激光/荧光笔：会丢失预测状态，120 FPS 实测笔尖回跳约 40 px；压缩约 2 px。
- 不改库：运行源需与上游逐字节一致。
- 不调高上限：按住越久补点越多，且普通笔与触摸橡皮的保护也读取该值。

## 回滚
改动集中在 `Draw3.DrawingController.cpp` 与 `Draw3.DwellCorrection.inl`，单次提交可整体回退。
