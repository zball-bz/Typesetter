# Typesetter v2 规范总纲与重铸路线图

> **状态**：草案（待审定） · **适用目标**：Typesetter v2 架构重铸
> **定位**：Web-first、近似 TeX/Typst 排版体验、支持现代出版物模板与主动打印分页的混合式网页排版引擎。

---

## 1. 产品目标与显式非目标

### 1.1 核心目标（按优先级排序）
1. **网页端出版级排版体验（主目标）**：
   - 在浏览器与静态出版物中提供接近 TeX/Typst 的段落断行（Knuth–Plass）、OpenType MATH 数学公式、多语言断词与精细 CJK 标点/禁则排版能力；
   - 保持 Web-first 的阅读体面：渐进首屏、无损选区与复制、可用搜索与无障碍语义、响应式重排与主动打印分页。
2. **现代出版物模板生态（新增核心能力）**：
   - 内置 LaTeX `\documentclass` / Typst `#show:` 级别的整篇模板包裹能力（`#template`）与宏包混入能力（`#use`），并支持以 `.mjs` 与原生 `.tsm`（`#export`）两种方式编写和复用模板。
3. **富有表达力且低心智负担的结构化标记语言（次要目标）**：
   - 清洗 `.tsm` v1 增量演化累积的语法歧义与三端漂移，提供基于 v1 AST 的确定性迁移工具 `v1 -> v2`。

### 1.2 v2 显式非目标（Explicit Non-Goals）
为避免第二系统效应与复杂度爆炸，以下能力**明确不纳入 v2**：
- ❌ 自研独立脚本语言或 JS 解释器（坚持路线 1A：可信 JS 扩展 + 安全静态纯数据模式）；
- ❌ 浏览器内置 HarfBuzz/Skia 级全量自绘光栅/Canvas 替代 DOM（坚持路线 2A：Canvas 2D 测量 + 原生 DOM 排布）；
- ❌ 报纸式多栏自动平衡、非矩形异形图文绕排；
- ❌ 印前专业印刷特性（CMYK 分色、出血线、裁切标记、专色）；
- ❌ 完整通用 UAX #9 复杂双向混合排版引擎（v2 保证保留 BiDi 控制符与基础 `dir` 语义，不引入完整 BiDi 重排算法）。

---

## 2. 五项顶层架构决策（已锁定）

| 决策域 | 选定路线 | 核心约束与边界 | 详述文档 |
| --- | --- | --- | --- |
| **1. 脚本与信任模型** | **路线 1A：宿主可信 JS + `trust: 'safe'` 纯数据模式** | 信任控制（`trust: 'trusted' \| 'safe'`）与输出版式（`profile: 'page' \| 'feed'`）解耦；可信模式支持完整 ESM/JS 扩展；不可信场景启用 **`trust: 'safe'`**（禁用用户 JS 与 `#raw`，纯数据参数编译为无孔洞 `LowerProgram` 字节码并由同一宿主 VM 解释执行，仅允许调用内置/宿主预解析白名单模板）。热编辑孔洞改用严格词法 **`AsyncFunction` 执行器**，消除 `blob:`/`file:` 动态 `import()` 引起的 V8 模块表泄漏；ESM `import()` 仅保留给静态缓存的可信模块。 | [02-templates-and-execution.md](./02-templates-and-execution.md) |
| **2. 整形、样式与绘制** | **路线 2A：Canvas 2D 测量 + 原生 DOM + 三层样式 class 化** | 补全 `features`/`lang`/`dppx` 测量契约（含 provider 全键缓存与 DOM 回退单位定义）；将合约/主题/动态规则全部原子化纳入显式 CSS `@layer`；DOM 样式拆为三层：**Paint-only 零权重 `:where()` 类**、**引擎生成的内容哈希 `.tsr-s-<16hex>`（64-bit 规范化声明哈希）度量类（按目标样式表去重投递）**、**仅保留几何坐标的内联 `style`**（`profile: 'feed'` 可选内联降级）。用结构化块帧与契约校验过的 Pre-Paint 签名替代 `commit.mjs` HTML 字符串切片。 | [05-protocol-runtime-perf.md](./05-protocol-runtime-perf.md) |
| **3. `.tsm` v2 语法与迁移** | **接受 Breaking Changes + 提供 `v1 -> v2` AST 转换器** | `syntax.def` 单源同步 C++/Tree-sitter（含外部扫描器）/VS Code；保留独立段 `$ ... $` 展示公式与行内 `$x$` 边界守卫，**禁止空公式并将文本态 `$$` 定义为字面 `$`（同时保留 `\$`）**；**`\` 替代 `;` 作为正文 splice 终止符**（`\\` 输出反斜杠）；移除 `$` 出 `SpliceCont`；expression 内用 `#[...]` 区分内容与 `[a,b]` 数组；取消一般区域 `|` 魔法，所有围栏统一采用 `FenceP` 静态 AST 并引入 `verbatim -> parse` 宏分派与 `ctx.parse` 分片映射。 | [01-syntax-and-migration.md](./01-syntax-and-migration.md) |
| **4. Web-first + 主动打印分页** | **Web 流式为主，主动分页与纸面装饰为辅** | 屏幕版响应式重排；打印版（`media: paged`）支持统一纸张几何方程、对称边距、`#pagebreak()`、`keep`、跨页多行表头、按稳定标识关联的页底/续页/超长脚注、页浮动与边框裁切；**运行页眉/运行页脚（单行限宽与溢出裁切）仅打印版显示，Web 版忽略**；**脚注 `^[...]` 打印版置引用所在页底，Web 版默认收拢到 `#notes()`（置于首个 `#bibliography` 之前）**。 | [04-typesetting-math-print.md](./04-typesetting-math-print.md) |
| **5. 内置模板系统** | **`#template` / `#use` / `#export` + 4 级配置优先级** | 模板拆为 `setup(ctx, opts)`（声明元素/配置/Token/字体）与 `layout(body, ctx, opts)`（整篇包裹，支持栈式叠加与带 `minStackHeight`/`decl_mark` 时序保真的正文捕获），可用 `.mjs` 或 `.tsm`（`#export`）编写；内置 `tsm:article`/`tsm:paper`/`tsm:book` 等；4 级优先级 `EngineDefault < TemplateDefault < DocSetting < HostOverride`。 | [02-templates-and-execution.md](./02-templates-and-execution.md) |

---

## 3. v2 修正后的 11 阶段管线模型

相较于 v1（`SoftBreak` 在 `Ingest/Model` 阶段且在 `Resolve` 之前执行，导致 `@ref`/`#field`/`#note` 破坏 CJK 软换行），v2 将 **`SoftBreak` 显式移至 `Resolve` 之后、固定为独立 Stage**：

```
Compile (C++)         : .tsm -> Skeleton -> AST -> LowerProgram (+ PureData 常量池) + HoleJS
   ↓  (Once; 纯静态/PureData 文档无 HoleJS)
Execute (Host JS)     : AsyncFunction / Host VM 执行 HoleJS + LowerProgram + #template/#use 捕获与展开 -> OpBuf (+ Op::SETTING/FONT/TOKEN)
   ↓  (Once)
Ingest (C++)          : OpBuf 解码与边界校验 -> 归并 TemplateDefault < DocSetting < HostOverride -> 规范化树 + 注册表
   ↓  (Once)
Resolve (C++)         : 编号、索引（保留 titleNode/row.node 句柄）、交叉引用（含标题引用防环）、文献/流收集 -> 展开语义实例、解析 @ref/#field
   ↓  (Once)
SoftBreak (C++)       : ★ 在已解析文本与标题克隆子树上处理换行空格/CRLF/textSpace:pre；随后运行 refreshExcerpts 更新 Instance::title/Row::bodyText；产出 semantic/docinfo/labels/contents
   ↓  (Once)
BoxTree (C++)         : 块盒树、浮动/表格结构、页眉页脚槽位与分页标记准备
   ↓  (PidRetry)
Emit (C++)            : HList 整形（分区域 CJK 禁则/标点挤压/连字符提示/MathIR 制备 + media:paged 预发页眉页脚文本）
   ↓  (Resumable)
Measure (C++ ↔ Host)  : 并行资源拉取（字体/宽度/vmet/ink/codeTokens/hyphPatterns/boxInfo + 预测量页眉页脚字体与标题）+ 两级 Math 布局缓存
   ↓  (Provisional <= 2 轮宿主盒)
Layout (C++)          : ParShape 浮动排斥 + Knuth-Plass 断行 + 表格轨道 + 行内/块盒定位
   ↓  (独立分支，Reentrant / 键控分支缓存按需执行)
Paginate (C++)        : 主动分页、跨页多行表头、稳定标识脚注插页与续页同步、边框页内裁切、装配单行限宽页眉页脚（纯 Reentrant）
   ↓  (独立分支，Reentrant)
Paint (C++)           : DisplayList + 内容哈希样式表 (.tsr-s-<16hex> / :where(.tsr-p-<16hex>)) + 契约化块签名去重的结构化 RenderResult / 静态 HTML
```

**关键相位修正**：
1. **`SoftBreak` 产物边界与摘录同步**：`products.def` 将 `tree`、`index`、`semantic`、`references`、`docinfo`、`labels`、`contents` 从 `Stage::Resolve` 调整为依赖 `Stage::SoftBreak`；`Doc::ingest()` 推进至 `validThrough = Stage::SoftBreak`。`Resolve` 阶段保留 `Instance::titleNode` / `Row::node` 并带循环保护地物化标题/引用子树；`SoftBreak` 处理完毕后再执行 `refreshExcerpts` 写入最终 `Instance::title` / `Row::bodyText`，确保含 `@ref` 的多行 CJK 标题、目录、标签清单与正文 100% 一致。
2. **`Doc::configure()` 与层级 presence 掩码**：`Doc` 独立维护 `hostCfg_`+`hostMask_`、`templateCfg_`+`templateMask_`、`docCfg_`+`docMask_`；即使宿主设置与当前有效值相同，只要显式传入也**MUST**记录在 `hostMask_` 中以在 `forkInto` 后继续压制模板/文档默认值。当变更命中正在进行中的 `PidRetry`/`Resumable` 阶段（甚至当 `validThrough` 仅在 `BoxTree`/`Emit` 但 `!tops.empty() || faces.count() || !waitBoxes.empty()`）时，**MUST** 清除 `faces.memo_`、`sessionMk_`、相关 `metrics` 及未完 `emitted`/`MathData::box` 状态；同时分支级设置（如 `render.idPrefix`、`page.*`）即使在 `validThrough <= Stage::Layout` 时也触发对应分支缓存失效。
3. **`Paginate` 与 `Paint` 键控正交分支状态**：保留线性 `validThrough` 至 `Stage::Layout`，将 `Paginate` 与 `Paint` 升级为 `Layout` 之后的独立键控分支缓存（`paged_` 绑定 `pageCacheKey`，`painted_` 绑定 `paintCacheKey`）。任意影响 Paint 或 Paginate 的设置补丁（含未改 `Layout` 的 `render.idPrefix`、`page.height`）及 `tsr2_get(..., optsJson)` 中的分支参数变化均会按分支键精确失效或重算，彻底消灭 `tsr2_get("html"|"dl"|"paged")` 恒空或返回过期前缀/页高产物的漏洞。

---

## 4. 保留 vs. 重铸模块边界（Strangler 模式）

| 策略 | 模块 / 文件 | 重构范围说明 |
| --- | --- | --- |
| **保留并加固（~55%）** | `ops/ops.def` / `schema.json` / `tools/gen-*.mjs` | 保留声明式代码生成骨架；补全 `mathc.py`/`hyphc.mjs`/`gen-entities` 纳入 `gen-all.mjs`，补全 `assertAbi()` 与 C++ 缓冲边界校验。 |
| | `break/` (`break.cc`, `break.h`, `items.h`) | 保留 Knuth–Plass 核心搜索；修复 `penThousandths` 溢出、`shrinkThreshold=1.0` 除零、`\\` 连续断行、移除全局 `static`、引入活跃列表上限与免序列化 128-bit `BreakMemo`。 |
| | `hyphen/` + `tools/hyphc.mjs` | 保留 Liang 字典编译；补充参数校验与 NFD→NFC 归一化。 |
| | `math/font.cc` + `tools/mathc.py` + `ucdc.mjs` | 保留 `.tsmf` 与 UCD 编译器；修字体值域校验、多字体 UPEM、`--woff2` 误覆写与 `CC::Emoji`/半角映射。 |
| | `test/golden/*` + `examples/real-world/*` | 保留 4000+ golden 语料与真实书稿；修正 `corpus-run.mjs` 退出码、`tests.cc` 5/9 fuzz 路由与 `bench-edit.mjs`。 |
| **按新 Spec 重铸（~45%）** | **前端编译器 & 工具链语法** (`syntax/`, `linepass/`, `inline/`, `codegen/`, `grammar/`, `editors/vscode-tsm/`) | 以 `syntax.def` 统一三端文法（含 Tree-sitter 外部扫描器）；实现 v2 `$`/`$$`/`\`/`>`/统一 `FenceP` 宏与 `ctx.parse` 分片映射/`LCONST` Pure Data 分层；用 Arena `u32` 切片取代字符串化 `rawmap`/`seps`/`lines`；收紧 WASM 递归深度与栈上限；基于冻结的 v1 阅读器实现 `v1 -> v2` 迁移器。 |
| | **模板 & JS 运行时** (`runtime/src/worker/`, `shared/lower.mjs`, `stdlib.mjs`, `resources/`) | 实现 `#template`/`#use`/`#export` 两阶段、`Op::SETTING/FONT/TOKEN`、`AsyncFunction` 严格词法执行器与 `trust: 'safe'` 校验；重构 `stdlib.mjs` 拆出纯函数并全用 `Object.create(null)` 消原型污染；并行冷启动与并行资源拉取；加固 `ResourceLocator` 与预解析安全模板加载。 |
| | **样式级联、语义与 `Doc` 生命周期** (`doc.h`→`doc.cc`, `cascade.cc`, `normalize.cc`, `softbreak.cc`, `semantic/`) | 拆分 1578 行 `doc.h`；`Doc::attach(std::shared_ptr<Session>)` 共享控制块消 UAF；`ext_` 保词法作用域的位掩码/跳表指针索引；统一 `Styling` 与 `NodeProps`；修复 `dterm-item`/重复 `#bibliography`/CLDR/循环 `ref`/`titleNode` 延时摘录/账本限额。 |
| | **排版 `HlInline` + `MathIR` + `Layout`/`Paginate`** (`emit.cc`, `math/ir.cc`, `layout.cc`, `paginate.cc`) | 拆解 `HlInline` 11 个隐式状态成员、重铸 CJK 禁则与分区域表；类型化 Math IR（修 `limits` 与 `Prim::Variant`、两级生命周期隔离的 `MathBox` 缓存）；修复表格 `intrinsic`/浮动 `clearY`/跨页表头/边框裁切/统一纸盒方程与稳定 ID 脚注续页/单行页眉页脚。 |
| | **三层样式渲染 & DOM 提交 & 静态导出** (`render/`, `paint.cc`, `commit.mjs`, `copy.mjs`, `shell.mjs`, `export.mjs`, `tsm-project.mjs`) | 原子 `@layer` 包裹与规范化 16-hex `.tsr-s-*` 样式表（按目标容器去重投递）；契约化块签名指纹与差分测试兜底；结构化 `RenderResult` 消灭 `commit.mjs` 字符串切片；Batch `measureHtml`；补齐 Canvas↔DOM 全键缓存与 Print 契约；修复 `exportStatic` 安全水合传播与 XSS/`hyph`。 |

---

## 5. 分阶段重铸实施计划（工期为初估，由阶段 0 基准最终校准）

> **阶段依赖原则**：由于 `trust: 'safe'` 与 `.tsm` 模板均依赖 **Pure Data 常量表示与 `#[...]` 表达式内容语法**，且 `v1 -> v2` 迁移依赖**冻结后的 v1 前端基线**，重铸路线图将上述基础能力前置至阶段 0–1，避免阶段倒挂。

- **阶段 0：冻结 v1 基线、度量尺与门禁先行（约 1–2 周）**
  1. 冻结独立可调用的 **v1 前端阅读器快照（`tsrc-v1`）**，专供阶段 4 AST `v1 -> v2` 迁移器与双版本语义对比使用。
  2. 修复 `corpus-run.mjs`（Gate G6 非零退出）、`tests.cc` 5/9 fuzz 回归路由、`typeset.spec.mjs` 死断言与“失败编辑”用例。
  3. 重写 `bench-edit.mjs`：固定测试环境/视口（`680px`）/字库缓存态，启用 `progressive: true` 分别测量**语义首屏提交**与 **`requestAnimationFrame` 完整首帧**，使用 P50/P90/P99 分位数与真实语料（HoTT/PBR/维基活字）+ 保留活内存/热身增长检测，建立阶段 0 校准基准并反推各阶段定量目标日期。
  4. 补齐 6 个核心引擎 Fuzz 目标（Layout/Paginate/Grid/Math/Hyphen/Cascade）与静态水合 Playwright E2E。
- **阶段 1：底座止血、安全边界、Pure Data 与样式协议（约 2–3 周）**
  1. WASM `-sSTACK_SIZE=524288`、全阶段深度/节点上限、Worker `instanceEpoch` + 宿主单调代次递增的 `RuntimeError` 全会话重建；`Doc::attach(std::shared_ptr<Session>)`（含 `forkInto` 与 C ABI 共享控制块）；补全 C ABI 空指针/负长校验与 `tsr2_get` 键控分支失效（返回 4 字节零长头）；修 `hash128.h`、`codec.cc`、`json.h`、`penThousandths`、`paint.cc` OOB、`wideFlips` 切片、`rowspan/colspan` 上限。
  2. **前置落地 Pure Data 分层编码与执行**：在 `LowerProgram` 中实现 `LCONST::Object` / `LCONST::Content`（与 `#[...]` 表达式内容语法）及线性受限宿主 VM 执行路径，解锁真正零 JS 孔洞的 **`trust: 'safe'`** 全链路开关（`compile -> execute -> fragments -> renderTsm -> exportStatic -> 水合兜底`），叠加严格词法 `AsyncFunction` 执行器、`#raw` 默认关闭、Worker 单泵并发锁、`imageProvider` 超时取消、并行冷启动与并行 `ResourceJob.answer()`、Batch `measureHtml`。
  3. 落地原子 `@layer` 三层样式 class 化（`.tsr-s-<16hex>` + 按目标容器去重投递）、契约化块签名与结构化 `RenderResult`/`commit.mjs`，并修复 `exportStatic`/`tsm-project`/`rulesToCss`/`copy.mjs`/`print.mjs`。
- **阶段 2：模型、级联、语义与模板系统（约 2–3 周）**
  1. 落地 `#template` / `#use` / `#export` 两阶段机制（统一 `setup(ctx, opts)` / `layout(body, ctx, opts)`、样式栈 `minStackHeight` 保底与 `decl_mark` 时序保真捕获、`SourceId` 溯源）、4 级配置优先级（`Op::SETTING`/`FONT`/`TOKEN` 限定文档根容器 + `hostMask_` 显式存在追踪）、`source.frontMatter -> $.meta` 与内置 `tsm:article`/`tsm:paper`/`tsm:book` 模板（安全模式使用预解析可信工厂并递归校验 `#[...]` 子孙）。
  2. 重构 `Cascade`（保词法作用域的 `ext_` `kindMask` + 链指针索引、默认值匹配、`STYLE_PUSH`/`reenter` 统一）与 `Resolve -> SoftBreak` 管线相位（延后 `refreshExcerpts` 与标题循环保护），修复所有语义/CLDR/重复书目崩溃与 `Doc::arena` 泄漏。
- **阶段 3：排版内核、数学 IR 与主动打印分页（约 3 周）**
  1. 拆分重铸 `HlInline` 与分区域 CJK 挤压表，全面通过 `lintHList` 与新增多语种排版回归。
  2. 落地类型化 Math IR（修 `limits`、`Prim::Variant`、`NUL` 防护、`$.math.fn` 预算与两级生命周期隔离的 `MathBox` 缓存）。
  3. 修复 `Layout`/`Paginate` 表格、浮动、多行表头、边框裁切与统一纸盒方程/稳定 ID 续页脚注/单行限宽页眉页脚；先按 `paintBlock` 差分预言机校验 Pre-Paint 块签名后再切换跳过优化。
- **阶段 4：`.tsm` v2 破坏性语法收口、三端统一与迁移（约 2 周）**
  1. 落地其余 v2 破坏性前端语法（`$`/`$$`/`\`/`>`/去一般区域 `|` 与统一 `FenceP` 宏分派、`ctx.parse` 分片映射）与 Arena `u32` AST 切片（`OpBuf` 跨编辑分片复用延后至节点/偏移/副作用重定位证明后再立项）。
  2. 以 `syntax.def` 单源重新生成 Tree-sitter 外部扫描器与 TextMate 语法，通过含不完整输入定界符对拍的 CI 门禁；使用阶段 0 冻结的 `tsrc-v1` 运行 `tools/migrate-v1-to-v2.mjs` 迁移全仓 fixtures 与真实语料并验证零语义损失。

---

## 6. 原代码审计 P0/P1 问题闭环追踪矩阵

| 原审计严重问题 | 根治 Spec 章节 |
| --- | --- |
| WASM 64 KiB 栈溢出、`#let` 绕过 `kMaxNesting`、单例 WASM 永久中毒 | `01 §6`, `05 §3` (第 3 条) |
| Worker 双 `pump()` 竞态导致的 WASM UAF/Double-Free | `05 §3` (第 1 条) |
| `Doc::forkInto` 导致的 `Session` UAF、C ABI 空指针/负长越界、`tsr2_get` 恒空 | `05 §1.3`, `05 §3` (第 3 条) |
| `paint.cc:505` `dumpDisplayList` 越界读 | `04 §5.2` |
| 重复 `#bibliography` 空指针崩溃、循环 `ref` 栈溢出、计数器/`rowspan` OOM | `03 §5.1`, `04 §5.1` |
| Math 输出字面 `NUL` 截断 HTML、`$.math.fn` 指数爆炸、`limits`/`Prim::Variant` 失效 | `04 §4.1`, `04 §4.2`, `04 §4.3` |
| `penThousandths` i32 溢出、`shrinkThreshold=1.0` 除零、`\\` 吞并、全局变量竞态 | `04 §1.2`, `04 §3` |
| 双轨代码块未切 `wideFlips` 致 UTF-8 截断与 $O(L^2)$ 内存 | `04 §2.3` |
| 无沙箱动态 `import()` 与 `#raw` 默认暴露、`exportStatic` XSS/`</script>`/`docDir`/`hyph` | `02 §4`, `05 §5.1` |
| `imageProvider` 无超时死锁、`Lowering.u()` 死循环、V8 ESM 模块泄漏、`hyphProvider` 错误缓存 | `02 §3.1`, `02 §3.2`, `05 §3` (第 2 条) |
| `commit.mjs` 硬切 HTML 破坏 `overflow-x:auto` 与截断 DOM、重复键碰撞、`postResult` 越界读 | `05 §1.2` |
| CJK 缩进后/开括号后/`。（`/`）っ`/韩文/繁体日本挤压表失效 | `04 §1.2`, `04 §2.1` |
| `CanvasMeasurer` 丢 `features`/`lang`/`dppx`、相对字体、中途加载未失效 `FaceTable::memo_`、打印丢 `--tsr-lh-*`、复制丢链接公式 | `00 §3`, `05 §2` (第 1–4 条) |
| `STYLE_PUSH` 丢 `NodeProps`、`reenter` 丢 8 字段、`Resolve/SoftBreak` 错序、`dterm-item` 失效 | `03 §3.1`, `03 §4`, `03 §5.2` |
| `hash128.h` 确定性碰撞、`rulesToCss` `listMarker` 注释注入/字号乘积漏算、`snprintf` 栈越界读 | `05 §1.3` |
| 冷启动 4s 串行瀑布流、资源串行拉取、单公式 5× 重布局、`RenderResult` 空转重绘、主线程 6 处同步回流 | `04 §4.3`, `05 §1.2`, `05 §2`, `05 §4.1`, `05 §4.2` |
| `bench-edit` 假语法漏 rAF、`corpus-run` 退出码、5/9 fuzz 路由错误、代码生成/ABI/Span 检查缺口 | `05 §5.2`, `05 §6` |
