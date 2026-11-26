# Spec 05: 协议、三层样式渲染、性能预算与验证门禁规范

> 本规范定义三层样式 class 化、结构化 `RenderResult`、Canvas↔DOM 测量契约、Worker 并发与 WASM 韧性、安全静态导出，以及量化的执行效率预算与验证门禁。

---

## 1. 三层样式 class 化与结构化 `RenderResult` 协议

### 1.1 样式分层规则（核心决定）
除输出预设 **`profile: 'feed'`**（邮件/RSS 客户端要求保留内联 fallback；注意该字段与安全模型 `trust: 'trusted' | 'safe'` 完全正交）外，引擎输出 HTML **MUST** 遵循严格三层切分，并通过显式 `@layer tsr-theme, tsr-contract, tsr-metrics, tsr-behaviors;` 控制层叠优先级——`shell.mjs`、`export.mjs` 与 `print.mjs` **MUST 将所有引擎注入样式（含合约 `TSR_CSS`、主题 `THEME_CSS`、`:where(.tsr-p-*)`、`rulesToCss`、`.tsr-s-*` 与行为样式）原子化包裹在各自 `@layer` 内**，严禁再插入未分层的普通 `<style>` 覆盖 `@layer` 度量类：
1. **第 1 层（Paint-only 语义与主题层）**：
   - 静态主题与语义规则放入零优先级 `:where(...)` CSS 规则或限定于文档根容器（`.tsr-doc`/`#tsr-root`/`[data-tsr-print="root"]`）的 `--tsr-*` CSS 变量（绝不写全局 `:root`）；
   - 作者动态行内/盒模型绘制属性（如 `#style({ color: "#b91c1c" })`、`boxBackground`、`boxBorderColor`、装饰线色）统一归并生成**零优先级动态绘制类 `:where(.tsr-p-<16hex>)`**，确保暗色模式与 `@media print` 无需 `!important` 即可覆写；
   - **`lang="..."` 保持为 HTML 属性**（不写入 CSS，供 OpenType `'locl'` 整形与无障碍读取）。
2. **第 2 层（`StyleTable` 度量样式去重 class，64-bit 哈希与按目标容器投递）**：
   - 基于 `StyleTable` 输出的**规范化最终 CSS 声明文本**（含解析后字体族/特性字符串、`rulesToCss` 乘算后的有效字号 `emPx(basePx, sty)`、修饰线/字重等全量可见声明，而非文档局部 `StrRef` 下标）做修复后的 128-bit 哈希，取 **16 位十六进制字符（64-bit，前缀 `.tsr-s-<16hex>` / `:where(.tsr-p-<16hex>)`）** 并在发射表内附带碰撞探测确定性后缀兜底（`-1`/`-2`）；保留 `.tsr-b`/`.tsr-i`/`.tsr-cjk`/`.tsr-code`/`.tsr-pre`/`.tsr-sup`/`.tsr-marker` 等结构与合约类名钩子；
   - **按目标样式表无脱节投递（禁止 Worker 全局“已发送”记忆）**：由于旧帧可能被 `commit.mjs` 按过期 `generation` 丢弃，且同一 Worker 可服务多文档容器、独立打印容器及静态导出，Worker 严禁依赖全局“曾发送过”状态省略 CSS 规则——在 `TSRR` 帧头 JSON 附带本帧 `styles` 规则字典，并新增 `tsr2_get("paintcss")` 供 `render()` / `renderPaged()` / `renderSemantic()` / `renderTsm()` 获取完整去重样式表；主线程按目标根容器通过 `document.adoptedStyleSheets`（`CSSStyleSheet.replaceSync`）或单一 `<style data-tsr-styles>` 挂载，静态导出直接嵌入 `<style>`（同步更新 `tools/check-project.mjs` 字体尺寸断言）。去重投递采用以下二选一（推荐默认路径 A）：
     - **(A) 单帧完整所需规则随帧下发**（实际文档通常仅 20–80 条短规则、仅数 KB），`commit()` / `print()` 原子更新目标根容器所属样式表；或
     - **(B) 目标样式表显式回传已持哈希列表 `heldStyleHashes`**（新建容器、`StaleKeys` 失败、`print.mjs` 新建打印根及静态导出均传空集合）；
   - **必测门禁**：覆盖被覆盖抛弃帧（dropped frame）、同页双容器不同模板、新建打印容器与静态水合场景。
3. **第 3 层（逐行/逐字形连续几何定位）**：仅保留连续坐标与微调间距（`left`、`top`、`width`、`height`、`letter-spacing`、`margin-left`、`margin-right`、`margin-bottom`、`overflow-x:auto` 等容器滚动属性）于内联 `style`。

### 1.2 结构化 `RenderResult` 协议与契约化预判签名（消灭 HTML 字符串硬切）
1. **引擎端契约化规范指纹与差分兜底**：
   - 布局与分页期间将 `srcEnd`（`s1`）与解析完成的锚点描述子关联到块状态之上，并将展示数学 `data-copy-group` 改为**块内相对偏移**（`n.span.start - b.srcBase`，避免上方增删字符波及未改动公式块键）；
   - **精确划分可重定位外层属性 vs. 规范块体签名输入**：
     - **可原地重定位外层属性**（不计入签名，由 `commit.mjs` 原地更新）：`pid`、`srcBase`/`data-s0`、`gapAfterPx`/`margin-bottom`、竖直偏移；
     - **块体规范指纹输入契约**：严格汇总 `paintBlock` + `writeBlockOpen(..., positional=false)` + `writeBlockNodes` 消费的所有可见输出输入，包括：块标签/`role`/`classes`/`scrollX`/`dir`/`lang`/框盒形态、`TopBlock` 全部文字与元素单元、块内相对源码跨度 `span - srcBase`、各样式的 64-bit 规范内容哈希、已解析的完整 `LinkTarget` `href`（含 `project.urls` 与 `idPrefix`）、带 `idPrefix` 的块/行内锚点、`CopyMode`/`copyText`/相对 `copyGroup`、代码高亮 Token、图像与原生盒载荷、`MathBox` 语义盒结构、`ParaFrame` 每行与分片精确几何布局，以及 `PaintSettings` 影响子集（`baseSizePx`、`idPrefix`、`runWidths`、`mathMode`）；
   - **差分预言机（Differential Oracle）门禁**：CI 与调试构建保留全量序列化哈希路径作为预言机——凡判定相等的 Block Signature Key **MUST** 产出字节级完全一致的规范块体 HTML、锚点列表与相对源码映射；任意尚未完成覆盖验证的块形态一律显式退回调用 `paintBlock` + 内容哈希兜底。
   - 对命中 `held` 的已验证未改动块：跳过 `paintBlock()`、DisplayList 构建与 HTML 字符串序列化，仅在帧头输出轻量结构化位姿记录 `{ pid, s0, s1, hPx, gapPx, scrollX, role, key }`。
2. **零额外整帧拷贝与 JS 解码边界校验**：
   - `Doc::renderResult` 直接按协议预留前导 4 字节长度槽位写入单一连续缓冲区，移除 `wasm_api.cc` 额外整串拷贝进 `d->htmlOut` 的重复搬运；Worker ↔ Main-Thread 间二进制缓冲（`heldKeys`、`RenderResult`、资源批）使用 `Transferable` `ArrayBuffer`；
   - `worker.mjs::postResult` **MUST** 校验返回帧 `len >= 12` 且 `tableEnd <= len`，拒绝 `!renderReady()` 产生 0 长帧时的越界读取（见 `doc.h` 并发 `relayout` 竞态）。
3. **主线程 DOM `commit.mjs` 重铸**：
   - 严禁再对序列化 HTML 调用 `indexOf(' data-pid="')` / `indexOf(';margin-bottom:')` 做字符串切片（彻底消灭 `overflow-x:auto` 被撕毁及内容含 `;margin-bottom:` 导致整块截断）；
   - 保持块引用不变时，直接用 `el.dataset.pid` / `el.dataset.s0` / `el.style.marginBottom` 原位更新 DOM 属性；
   - 当同一文档存在内容完全一致的两个块时，块实例列表按位置配对或附带序号区分缓存条目，确保 `sessionHtml()` 不发生键覆盖碰撞。

### 1.3 序列化安全性、编码与可移植性修复
- **修复 `hash128.h` 碰撞**：尾块不足 8 字节时仅累加实际字节数 `len += nb`（或先混入 `totalLen` 再喂入补齐字），消除 `[0×7]` 与 `[0×7, 7]` 等确定性碰撞。
- **修复 `units16()`**：按 UTF-8 解码与替换语义统一计算 JS `TextDecoder` 对齐的 UTF-16 长度（同时上游保证所有文本均已完成非法字节消毒）。
- **修复 `rulesToCss` 安全性与算术一致性**：`cssSafe` **MUST** 拦截 `/*`、`*/` 与引号/反斜杠防止注释逃逸；`listMarker`（`PropId::listMarker`）输出加安全引号（`list-style-type:"..."`）；`rulesToCss` 计算 `font-size` 时同步乘以 `st.sizeMul`（对齐 `style_css.gen.h` 与 `semantic_html.cc`）。
- **修复 `tsr2_get` 真实 C ABI 与键控分支失效**：
  - 按 `wasm_api.cc` 真实签名 `const u8* tsr2_get(WasmDoc* d, const char* product, const char* optsJson)` 返回 `[u32 byteLen][bytes]`（无多余 `lenOut` 输出指针参数）；遇空 `d`、未知 `product`、前置阶段未就绪或非法 `optsJson` 时一律安全返回 **4 字节零长头 `[u32 0]`**；
  - `Doc` 以线性 `validThrough` 覆盖至 `Stage::Layout` 并配合独立的**键控分支缓存**（`painted_` 绑定 `paintKey`、`paged_` 绑定 `pageKey`，同时记录显式 `hostMask_`）；`Doc::configure()` 即使对 Paint-only（`render.idPrefix`）或 Paginate-only（`page.height`）设置变更不再误走 `(int)first > validThrough` 跳过分支清理，并在 `Doc::product`/`tsr2_get` 满足 `done(Layout)` 时按分支键惰性计算 `html`/`dl`/`paged`/`paintcss`；新增“渲染 → 改 `render.idPrefix` → 再渲染”与“同文档两次不同 `page.height` 分页”强门禁。
  - `typeset_html.cc` 与 `semantic_html.cc` 所有 `snprintf` 返回值均做 `< sizeof buf` 钳制防止栈越界读；`fmtPxBuf` 防大指数整数零被误裁及 `nanpx`/`infpx`；
  - 全部解析与序列化数值采用 `LC_NUMERIC` 无关的 `std::from_chars`/`std::to_chars`（或 C locale 实现），确保 Native 与 WASM 100% 数值一致；
  - 修复 `math_html.cc` 合成公式 `data-copy-group` 碰撞与 `data-s` 无符号下溢。

---

## 2. Canvas ↔ DOM 测量契约与浏览器体验

1. **测量键、Provider 记忆化全键与 DOM 特性回退边界**：
   - `canvasProviders` 必须将 `mk.lang`（设置 `ctx.lang` 触发表意文字 `'locl'` 区域变体）、`mk.dppx`（缩放精度）及支持的特性参数透传至 Worker `CanvasMeasurer`（同步对齐 `audit.mjs` 的测量字体设置）；同时 **`canvasProviders` 的回合内 `seen` 去重键（`textWidth`/`fontVmet`/`fontInk`）MUST 包含完整有效测量配置**（使用规范化后的全量键 `(fontKey, lang, caps, features, dppx)` 或其规范序列，严禁再用缺 `lang` 的 `fontKey + '\0' + text` 造成同字不同语种串用缓存宽度）；
   - **OpenType 特性与 DOM 回退度量契约**：由于 Web Worker `OffscreenCanvasRenderingContext2D` 不支持任意 `fontFeatureSettings`，当 `mk.features` 非空时，通过新增的**批量主线程 `measureTextDom` 能力**进行真实 DOM 测量——明确约定其**输出未取整浮点 CSS px 宽度与同 Canvas 基线对齐的 `asc`/`desc`/ink 单位**；并在单批次测同一段文本于两种 `lang` 与两种 `features` 下建立防串扰单测；
   - 设置 `ctx.font` 后校验非空字族与字体有效切换，禁止空字族（如默认 `fonts.monoCjk: ""`）沿用上一字体尺寸却错写进新 `fontKey` 缓存；
   - 按 `r.mk` 对待测词项分组批处理，消除混合文档中上千次 `ctx.font` 切换与每词 3 次对象分配；
   - `vmet`/`ink` 针对纯 CJK/符号字族增加代表字形探测，并在不支持指标时显式走失败降级而非伪造 `0`。
2. **字体加载路径与失效同步**：
   - Worker 侧 `new FontFace(...)` 对 `f.src` **MUST** 先按 `baseUrl` 规范化为绝对 URL；
   - 主线程 `injectedFonts` 去重键必须包含 `f.src`；
   - 当 Webfont 超时后延迟到达并更新 `host.loadedFaces` 时，`Doc::configure()` 必须失效 `faces.memo_`、`sessionMk_` 与待更新度量，保证重新以真实 Webfont 测量。
3. **批量宿主 HTML 测量（`measureHtmlIn`）**：
   - 将 N 个宿主测量 `raw` 盒合并为一次批量能力 RPC；主线程在同一个隐藏容器（挂在 `.tsr-doc` 继承相同字体与 CSS 变量）中**一次性插入全部探针（1 Write）、批量读取 `getBoundingClientRect`（1 Read）、一次性卸载**，且块级 `raw` 使用块探针（`display: block`）匹配 `.tsr-raw` 语义。
4. **打印、复制、选区、无障碍与行为生命周期**：
   - **打印**：`runPaginate` 返回容器 `lh`（`--tsr-lh-*`），`print.mjs` 将其注入打印根元素；`dispose()` 中断挂起打印任务并清理 `afterprint` 定时器；多文档实例隔离打印容器标识；
   - **复制（`copy.mjs`）**：递归收集带 `<a>` 包裹的内部公式（`[data-copy]` / `[data-copy-group]`）；判断 `range.intersectsNode(line)` 时精确排除 `endOffset === 0` 边界空交集；`semanticText` 保留 `<pre>` 空白；支持多选区 Range；
   - **文本层（`text-layer.mjs`）**：增量按 `commit` 变更 `ranges` 更新而非每按键全量重建；`uninstall()` 必须移除 `root` 上的 `aria-hidden="true"`；
   - **引用预览（`ref-preview.mjs`）**：消除 `place()` 写后即读布局抖动，增加 hover 过渡桥接、上下视口自动翻转、监听可滚动容器、`Escape` 关闭与 `aria-describedby`；
   - **引擎销毁（`engine.dispose()`）**：强制终止 `hlWorker` 线程并 reject 所有尚未完成的 `pending` Promise；`commitTo` 在 `StaleKeys` 重试后检查 `s.disposed`。

---

## 3. Worker 并发、WASM 韧性与 `Doc`/`Session` 生命周期

1. **Worker 邮箱严格串行锁（消除 UAF）**：
   - `enqueue()` 使用独立同步布尔标志 `s.pumping`（在调用 `pump()` 当场同步置为 `true`），严禁在 `await providersReady` 之后才设置占坑状态；
   - `dispose` 到达时立即跳过队列中所有被取代的未执行编译/排版任务。
2. **网络超时与失败恢复**：
   - `imageProvider` 的 `fetch()` 与流读取循环 **MUST** 绑定 `AbortController` 超时（复用 `policy.imageTimeoutMs`）并在 `stale()` 触发时主动 abort 取消；
   - `instantiateWasm` 在 `compileStreaming` 失败时自动回退到 `fetch() -> arrayBuffer() -> WebAssembly.instantiate()`，且加载失败时不永久锁死 `modPromise`；
   - `hyphProvider` 对失败请求在 catch 路径立即从内存缓存剔除（不再永久缓存被拒绝的 Promise）；
   - 当 Worker 或 Node `renderTsm` 捕获到 `WebAssembly.RuntimeError`（如不可预期 Trap）时，**MUST** 执行**全实例纪元（`instanceEpoch`）级重置与恢复**：
     1. 递增 Worker `instanceEpoch` 并立即拒绝/取消所有归属旧纪元的在途异步工作；
     2. 作废**所有**共享同一 WASM 实例的 `sessions` Map 文档句柄（`s.doc`）、清空 Worker 与主线程持有的 `heldKeys` / 样式表追踪及字体度量就绪映射，并维持**宿主侧单调递增 `generation`**（严禁在实例重建后把帧代号退回 `1`，避免 `commit.mjs` 丢弃恢复后的新帧）；
     3. 重建 WASM 实例与新 `Session`，依据保留的源码与配置重放当前活跃文档；
   - `askCapability` 成功后立即 `clearTimeout`，`tokenizeThere` 增加超时兜底。
3. **WASM 栈、ABI 校验与 `Session` 内存治理**：
   - Emscripten 链接参数显式提升栈大小至 **`-sSTACK_SIZE=524288`（512 KB）**，同时前端/数学/语义将递归深度严格限制在 `<= 64` 并逐步把深递归改为显式迭代；
   - **`Doc` 与 C ABI 共享 `std::shared_ptr<Session>`**：将 `Doc::session_` 升级为 `std::shared_ptr<Session>` 并提供 **`Doc::attach(std::shared_ptr<Session>)`**（由 `Doc::forkInto` 与 C/WASM `tsr2_session_*` 句柄共同持有同一控制块），彻底堵死原 `attach(Session*)` 裸指针路径在异常重建或 `forkInto` 下的 UAF 漏洞；
   - C ABI（`wasm_api.cc`）所有导出函数 **MUST** 校验指针非空（`d != nullptr`、`buf != nullptr` 等）与长度非负（`len >= 0`），`tsr_set_width`/`tsr_render_pages` 统一过校验器，禁止 `0` 地址读取与负长度转 `SIZE_MAX`；
   - JS 侧所有 `M._malloc` 检查非 `0` 返回值并以 `try/finally` 包裹 `M._free`，`provideAnswer` 检查 `_tsr2_provide` 返回码，`tokens.mjs` / `native_tokens.cc` 复用持久 `Parser` 与预编译 `TSQuery` 并检查 `parse()` 空返回；
   - `codec.cc` 在 `rows.resize()` 前校验剩余字节数并防 wasm32 32-bit 乘法溢出、验证 `strings[0].empty()` 及有效状态枚举；`JsonReader` 显式拒绝溢出成 `±Inf` 的数字（如 `1e500`）与 NUL；
   - `Session` 修复双队列重复占位与 `mkIds_`/`vmets_`/`inks_`/`tokens_` 无预算上限问题，所有缓存表统一纳入 `budgetBytes` 精确计数，并用 `SvHash` 消除查询时堆分配 `std::string`。

---

## 4. 冷启动与热编辑执行效率优化（核心性能工程）

### 4.1 并行化消除冷启动瀑布流
- **Worker `runTypeset` 并发调度与模板数学字体时机**：
  1. 收到 `typeset` 任务后，**同时并发启动**：(a) WASM 实例化、(b) `loadFonts(fonts)`、(c) `mathFontsOf(fonts, baseUrl)` 预取 `.tsmf`、以及 (d) 主线程 `settleFonts()`；
  2. 一旦 WASM 与 `Execute` 就绪：若模板/文档通过 `Op::FONT` 额外声明了已命中的本地/缓存 `.tsmf`，立即于 **`Ingest` 之前**并入 `inputs.mathFonts`；若存在未缓存的远端 `.tsmf`，**先出渐进语义首屏，绝对禁止阻塞等待 4s Webfont 截止时间**，待远端 `.tsmf` 拉取完备后再经由免重执行的 `tsr2_doc_fork` 刷新排版并标明首个语义帧的暂态属性；
  3. **`hlWorker` 按需延迟启动**：仅当 `codelangs` 产物非空（文档确有代码围栏）时才创建高亮 Worker 线程；
  4. **`ResourceJob.answer()` 并行派发**：同批多个资源类型（`boxInfo`、`hyphPatterns`、`codeTokens`、`fontVmet`、`fontInk`、`textWidth`）用 `Promise.all` 并发执行（且多语种 `hyphProvider` 内部同样并行），不让本地 Canvas 测量等待远程图片网络 I/O。

### 4.2 零冗余热编辑、协议独立版本化与渐进增强边界
- **缓冲池与数据结构**：`OpBuf` 改用可增长 `Uint8Array` + 共享 `DataView` 编码 `f64` + `TextEncoder.encodeInto` 单缓冲编码（消灭 `[]` 装箱、每数字新 `Uint8Array(8)` 与每文本 3 次 `Object.freeze`）；
- **独立协议版本控制**：`PROGRAM_ABI`（`LowerProgram` 二进制格式）、`OPBUF_VERSION`（`OpBuf` 编码）与 `HOST_PROTOCOL_VERSION`（`TSRQ`/`TSRA`/`TSRR` 帧协议）分别独立携带版本号并全量通过 `assertAbi()`；
- **延后跨编辑 `OpBuf` 切片复用（Post-v2）**：在未完成 `nodeId` / `stringId` / `span` 重定位与前置执行副作用纯度证明之前，**v2 不强求跨编辑切片 `OpBuf` 复用**，先激活局部窗口感知与零分配 `OpBuf` 编码（避免重定位污染语义）；
- **消除 `rectsOf` 空跑**：`shell.mjs` 仅在调用方提供了 `opts.onUpgrade` 时才在 `commit` 前后读取所有块 `getBoundingClientRect()`。

### 4.3 量化性能预算与内存稳定门禁（以阶段 0 基准最终校准）
下表为初始工程目标，最终各阶段验收阈值与日期**MUST**依据阶段 0 固定环境实测基线校准锁定。测试协议固定：固定宿主硬件/CPU 核型、固定无头 Chromium 版本、精确字节数的真实语料、明确区分冷/热字库与 Session 缓存态、固定 `680px` 视口；冷启动启用 `progressive: true` 并分别汇报**语义首屏提交**与 **`requestAnimationFrame` 完整首帧绘制**；所有耗时均报告 **P50 / P90 / P99 分位数**（严禁仅报告最小中位数）：

| 指标 | 文档样本与测量口径 | v2 初始目标预算（由阶段 0 校准） |
| --- | --- | --- |
| 冷启动语义首屏（含 WASM 初始化） | 50 KB (`hott`)，`progressive: true` 语义提交 | **P50 ≤ 60 ms** |
| 本地/离线冷启动完整排版（+rAF 首帧绘制） | 50 KB (`hott`)，本地资源无慢图 | **P50 ≤ 100 ms** |
| 热编辑增量更新（+rAF 真实帧提交） | 86 KB（200 节纯文），热态编辑 | **P50 ≤ 25 ms**（**P90 ≤ 35 ms**） |
| 热编辑增量更新（含 `#let`/`#f` 拼接） | 104 KB（200 节 splice），热态编辑 | **P50 ≤ 35 ms** |
| 热编辑中途脚本语法错（`syntax` 态，+rAF） | 104 KB 含错误隔离 | **P50 ≤ 40 ms**（现实测 110ms → 降幅 ≥ 63%） |
| 视口缩放重排 `relayout`（+rAF） | 86 KB（200 节） | **P50 ≤ 35 ms** |
| 内存稳定性（500 次连续编辑含 `syntax` 错） | 104 KB 含脚本；前 50 次热身 | 强制 GC 后**保留活 JS Heap 零趋势增长**；第 50 次热身之后 **WASM 线性内存与引擎自报 `Doc::arena`/`Session` 活字节（`<= budgetBytes`）零增长** |

---

## 5. 静态导出、多文档工程与代码生成链路

### 5.1 静态导出与项目构建修复（`export.mjs`, `static-page.mjs`, `tsm-project.mjs`）
1. **消除 XSS 与 HTML 破坏**：
   - `assets` 选项与路径全量经 URL/属性校验与转义，禁止向 `<script type="module">` 或 `<style>` 注入闭合标签或 JS；
   - `exportStatic` 对注入 `<style>` 内的所有字体/配置字符串（`fonts.body`/`cjk`/`mono` 等）除 `[<>{};]` 外**MUST** 同步过滤/转义 `/*`、`*/` 与 `\`，封堵 CSS 注释注入；
   - `<title>` 使用 `attr()` 完整转义（修复 `"R&D"` 变 `"RD"`）；
   - 水合源码负载 `<script type="text/plain" id="tsr-src">` **MUST** 改用 Base64 或 `<script type="application/json">` 安全序列化（`<` 转 `\u003c`），保证文档内 `</script>` 100% 无损还原；**并且完整透传 `trust: 'trusted' | 'safe'` 策略**——若导出页面为 `trust: 'safe'` 且浏览器端运行时**未预装宿主核准的安全模板注册表**（或无法维持同等级安全限制），**MUST 保持静态语义页面且禁用 `engine.typeset()` 浏览器端水合重放**，严禁携带原文在客户端静默恢复为 `trusted` JS 执行；
   - `embedResources` 仅替换对应目标语义 DOM 属性，严禁全局文本替换波及 `<code>` 示例代码；
   - `docDir` 经 `path.resolve()` 规范化后再拼接边界 `/`，兼容尾随斜杠输入。
2. **完整资产复制与项目路由**：
   - `copyAssets()` 补全拷贝 `runtime/assets/hyph/` 与模板/宿主声明的 Webfont/`.tsmf` 文件；
   - `tsm-project.mjs` 按 `tsm.project.json` 中 `urls` 映射写入对应输出目录（如 `two/index.html`），按相对目录结构隔离资产防止同名 `fig.png` 覆盖；
   - 文档 `ingest` 失败时优雅报错退出，不发生 `JSON.parse(undefined)` 崩溃；Pass A 仅计算标签（跳过冗余 HTML/CSS/代码高亮生成），并启用受控并发渲染章节；
   - `pack-dist.mjs` 先校验前置构建、用字节序 `sort` 保证确定性产物包（`--mtime`/`--numeric-owner`）、仅打包白名单文件；`serve.mjs` 与 `vscode-tsm/server.js` 路径校验补全尾部 `/` 分隔符。

### 5.2 代码生成与单源校验闭环（`tools/gen-*.mjs`, `mathc.py`, `redfa.mjs`）
- 将 `mathc.py`、`hyphc.mjs`、`gen-entities.mjs` 纳入 `gen-all.mjs` 统一 `--check` 门禁，并将 `rules-diff.mjs --check` 接入 `gate.sh`；更新 `syntax.def` 规则时同步升级 `check-print.mjs` 模糊字母表（覆盖 `$$` 与 `#n\x`）与相关 E2E 用例；
- 收紧 `tools/check-spans.mjs`：不再对同一行共享偏移 `at` 的非文本 run 放行 `made` 豁免，严格校验源码字符溯源；
- `mathc.py` 仅当显式指定 `--out` 时才写入主 `.woff2`（禁止编译副 `.tsmf` 时默认覆写 `fonts/euler-math.woff2`），`kContentHash` 对未压缩表计算确定性哈希；
- `assertAbi()`（`abi.mjs`）全量覆盖 `url_policy.def`、`languages.json`、`mathfont.gen.mjs`、`RULES_VERSION` 与 `renderVersion`；
- 对所有代码生成插值（字体名、路径、CSS 类、URL 策略）使用严格转义助手，验证 `VarChain < 65536` 与所有缓冲容量不越界；
- 对齐 `redfa.mjs` 与 JS RegExp 在 `\n`（`.` 语义）及非法 UTF-8 字节上的行为差异；修复 `ucdc.mjs` 同级 `INCLUDE` 伪循环。

---

## 6. 验证门禁与 Fuzz 矩阵升级

1. **修复现有失灵门禁**：
   - `tools/corpus-run.mjs` 发现任意 finding 时 **MUST** `process.exit(1)`；
   - 修复 `tools/bench-edit.mjs`（合法 `.tsm` + `rAF` 真实帧计时 + 真实书稿维度）；
   - 修复 `tools/gate.sh` `--only` 无参误通过与构建并发度；
   - 修复 `engine/test/tests.cc` Fuzz 回归分发器：按目录名准确路由全部 Fuzz 目标，不再把 `fuzz_settings`/`fuzz_resanswer` 等 5 个语料错误塞进 `doc.compile()`；
   - 修复 `test/e2e/typeset.spec.mjs` 死断言（第 890 行）与假失败编辑测试（第 967 行），并清理 `preview.spec.mjs` 临时目录。
2. **扩充 Fuzz 目标（补齐盲区）**：
   - 新增 6 个 libFuzzer 目标：`fuzz_typeset_full`（全管线到 `Paint`+`Paginate`）、`fuzz_math`（任意数学源码 + `MathEnv`）、`fuzz_hyphen`（任意断词字典输入）、`fuzz_registry_cascade`（任意 `semantics.*` + `style.rules`）、`fuzz_paginate_grid`（多表跨页 + 浮动 + 边框）、`fuzz_lower_js`（JS `decodeProgram` + `Lowering`）；
   - 在 WASM（而不仅是 Native）环境中运行深嵌套、OOM 边界与非法字节测试。
3. **强化真实浏览器与端到端门禁**：
   - 补齐静态导出页面浏览器水合 E2E（验证非英语断词字典加载、公式字体与 `</script>` 还原）以及完整的 **`2 × 2` 正交矩阵门禁（`trust: 'trusted' | 'safe'` × `profile: 'page' | 'feed'`，含“带 JS 脚本的 `trust: 'safe'` 页面静态导出与浏览器安全水合拦截”）**；
   - `wasm-goldens.mjs` 校验真实发布的 `typesetter.js` + `TSRA` 二进制回传协议 + 全产物（HTML/Paged/CSS/MathBox/Diags）parity；
   - `audit.mjs` 开启表格单元格检查、严格行底不重叠检查（`top >= prevBottom`）及含 `.tsr-sp` 的 CJK 挤压行基线检查，并补充真实中文字体/Webfont 渲染测试。
