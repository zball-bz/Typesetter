# Spec 04: 排版核心、多语言 CJK、数学引擎与主动打印分页规范

> 本规范定义形式化 HList 合法性、分区域 CJK 与 Unicode 规则、Knuth–Plass 数值安全性、类型化 Math IR 引擎，以及 Web-first 体系下的主动打印分页（页眉/页脚/页码、跨页表头、脚注同步与边框裁切）。

---

## 1. HList 形式化合法性与 `HlInline` 重铸（`emit.cc`）

### 1.1 模块拆解
将 2,415 行的 `emit.cc` 与拥有 11 个隐式可变成员的 `HlInline` 拆分为职责正交、状态显式传递的子组件：
1. **Inline Flattener**（展平树、跟踪 `attach`、解析字间上下文）；
2. **Script & Word Segmenter**（按语言/脚本切分拉丁词、URL、CJK 字符、Emoji、数学与内联对象）；
3. **Punctuation & Kinsoku Emitter**（标点挤压、禁则罚值与合法胶水配对生成）；
4. **Line Break Finalizer**（生成合法 `HList`）。

### 1.2 HList 合法性硬不变量（修复 4 类已知实测违规）
所有产出的 `HList` **MUST** 通过加强版 `lintHList` 静态检查：
1. **`Box(pend = kPenInf)` 后紧邻 `Glue(pend = 0)` 禁止漏发禁则惩罚**：
   - 在 `HlInline::finish()` 中，凡当前项要求禁止其后断行（`pend[i] == kPenInf`）而下一项为无惩罚 `Glue` 时，**MUST** 在 `Box` 与 `Glue` 之间发出 `Penalty(kPenInf)`。
   - **关闭问题**：彻底禁止“中文首行缩进 `par.indent` + 开引号 `“`”在缩进后立即断出空行，以及禁止“中文开括号 `（` + 空格”在 `（` 后断行（`（ hello）`）。
2. **`PunctCompress::Full` 闭开标点可断性（clreq §3.1.6）**：
   - 当闭标点/句逗后紧接开标点（如 `话。（另`、`”“`、`）（`、`，「`、`・（`）压缩掉中间空白胶水时，**MUST** 在两盒子间保留合法零罚值断点 `Penalty(0)`（而非沿用 `Box('。')` 身上的 `kPenInf` 导致两字四标点锁死）。
3. **`noBreakBefore()` 全胶水/零宽空白覆盖**：
   - `noBreakBefore()` 不仅约束 `GC::Word` / `GC::Autospace`，**MUST** 同样覆盖前驱 `GC::Blank`（闭标点后空白）、`GC::Fill` 以及经 ZWSP (`U+200B`) 或拉丁标点置零的盒子，保证 `）っ`、`」ー`、`》々`、`foo\u200B。` 绝不在非行首字符前断行。
4. **连续硬换行 `\\`、挂起 `nowrap` 与行尾重置**：
   - `HlInline::code()` **MUST** 在退出前重置 `nowrap`（消除内联代码污染后续节点）；
   - 连续 `\\` 与结尾 `\\` 各自发出独立 `Forced` 断行与空行骨架，`break.cc` 保持 `overfullLines` 索引与最终 `breakpoints` 1:1 严格对齐。

---

## 2. 分区域 CJK、Unicode、断词与代码网格规范

### 2.1 区域化标点挤压表（`rules/locale/`）
不再让全 CJK 共用一张静态 `zh-Hans` 挤出表，按区域拆分编译：
- **`zh-Hans`（简体中文）**：逗号/句号/顿号/分号/冒号/感叹/问号居左，可压缩右侧 0.5em；
- **`zh-Hant`（繁体中文）**：逗号/句号/顿号等**居中**（左右各让 0.25em，严禁按简体右挤 0.5em 导致相邻字重叠）；
- **`ja`（日文）**：遵照 JLREQ 区分全角问号/感叹号不按半角挤出，保留日文片假名/小假名/长音禁则；
- **`ko`（韩文）**：修复 `Prev::Wide` 绕过 `narrowNoStart` 的漏洞，禁止在 `.`, `,`, `/`, `)` 等狭义非行首符号前断行（`한글.` 不可拆行）。

### 2.2 Unicode 覆盖与统一分类
- 补全 `CC::Emoji` 规则映射（支持相邻 Emoji 间正常折行及 ZWJ 序列整簇不可切分）；
- 修正 `FF61..FF9F`（半角标点 `｡｢｣､･` 与半角片假名不再错归为 `CC::Ideo` / 全宽），补充 CJK 扩展 G/H（`U+30000..U+323AF`）与补充中文括号 `〘〙〚〛〝〞〟`；
- 统一 `grid.cc::eawWide` 与 `emit.cc::isWide` 的宽字符判定函数为单一真源；
- 严格 UTF-8 解码器（`support.h`）：显式拒绝过长编码（Overlong `0xC0 0x80`）、代理项码点与 `> 0x10FFFF`；
- NFD 组合字符断词：送入 `HyphenDict` 前对含组合音标的拉丁词做轻量 NFD→NFC 规范化，同时保留 `NbRigid`（`U+202F`）与法文单词的连字符机会、`U+2007` 数字空格保宽且与 `SPACE_PRE` 不被转为可伸展普通空格；
- **BiDi 支持边界（v2）**：保留文本中 BiDi 控制符不被拆词/阻断上下文，支持容器/段落 `dir` 属性透传；完整 UAX #9 双向行内视觉重排保留在 v2 范围之外（若文档含混排 RTL 片段且未指定隔离，保持可预期逻辑输出并支持通过属性标明）。

### 2.3 `HyphenDict::compile` 与代码块绘制修复
- `HyphenDict::compile` **MUST** 拒绝 `leftmin < 1` 或 `rightmin < 1`，过滤非法异常连字符位置并保证确定性排序。
- **代码块（`grid.cc` / `layout.cc` / `paint.cc`）**：
  - `emit.cc` 切片双轨侧栏代码块 `codeTable` 时，**MUST** 同步切片 `GridData::wideFlips` 到 `[lo, hi)` 行范围（消除第 `r > 0` 行用第 0 行字节偏移做 `substr` 导致的多字节 UTF-8 截断与 $O(L^2)$ 内存拷贝）；
  - `wrapGridLine` 按 grapheme 簇边界切分（不劈裂 ZWJ Emoji / 组合音标），且 `CodeCont` 续行缩进应用 `snapLatinPx` 保持垂直对齐；
  - 修复列表项内带行号代码块丢弃列表编号、以及 `gutterSu` 忽略自定义代码字号的漏洞。

---

## 3. Knuth–Plass 断行规范（`break.cc`, `items.h`）

1. **数值防溢出与防除零**：
   - `penThousandths(float p)` **MUST** 做饱和钳制（`clamp` 到 `[-kMaxStoredPen, +kMaxStoredPen]`，如 `[-1e8, +1e8]` 千分位内），彻底消灭惩罚值 `> 2.147e6` 时 `i32` 溢出成负奖分的问题；
   - `fitLine` 当 `shrinkThreshold == 1.0` 且压缩达极限（`1.0 + x <= 1e-12`）时返回 `kBadCap`（`NaN` 防护），且校验 `shrinkThreshold <= 1.0`。
2. **多遍搜索与线程安全**：
   - 未设置 `breaker.tolerance`（即跳过 pass 1/2 直接走最终 pass 3）时，**MUST NOT** 把 `emergencyStretch` 施加到正常行上；
   - 移除 `breakLinesCached` 内的进程级 `static` 暂存容器，改为调用帧局部或 `Session` 复用缓冲区，保证线程安全。
3. **反 DoS 复杂度防护与高效 `BreakMemo`**：
   - 限制活跃节点列表上限（如 `kMaxActiveNodes = 256` / 极限单调剪枝兜底），防止超宽版心或数千字长 CJK 段伴随高浮动体陷入 $O(N^2)$；
   - `BreakMemo` 键**直接对标准化只读输入流视图做修复后的 128-bit 哈希**（不构造全量副本键字符串；仅在极低碰撞后备需要时比对轻量签名），并计入完整的哈希桶与列表节点内存开销。

---

## 4. 类型化 Math IR 与 OpenType MATH 规范（`math/`）

### 4.1 类型化 Slot 模型（彻底杜绝 `Prim::Variant` 误改）
- 重构 `MNode::Call` 的槽位模型：`SlotKind` 明确区分 **`Slot::MathContent`**（数学语义子树）与 **`Slot::Keyword` / `Slot::Num` / `Slot::Align` / `Slot::TextArg`**（原语控制参数）。
- `Prim::Variant`（`bold`/`bb`/`italic`/`sans`/`mono`/`cal`/`frak`）映射字形变体时 **MUST** 仅递归变换 `Slot::MathContent` 子槽，**严禁**改写 `underline`/`underbrace`/`smash`/`cases`/`quad`/`space`/`big` 的关键字、对齐列与数值参数。

### 4.2 数学布局正确性修复
- **`limits()` 与 `$.math.op`**：`Prim::Limits` 将 `kFlagLimitsAlways | kFlagLimits` 标记在解包目标或其外层包装并确保 `layoutScript` 正确读取；`$.math.op` 的 `limits: "always"` 正确置 `kFlagLimitsAlways`。
- **多字体与 OpenType MATH 细节**：
  - `stretchHoriz` 计算最终装配宽度时使用被选字体的 `G->upem` 而非主字体 `F.upem`；
  - 装配循环从 `r = 0` 个扩展单元（extender）开始试装；
  - `equations` / `aligned` 右侧列首 `+`/`-`（如 `&+ b`）不再误降格为单目 `Ord`；
  - `attachLimits` 扩充外框以容纳斜体修正后的上下限偏移；
  - 模板展开的 `lr()`（如 `floor(x | y)`）保留 `mid` 可拉伸语义；
  - `layoutAccent`/`layoutHRule`/`layoutRadical` 统一走 `layout()` 处理非 `Run`（如单符号参数 `#s`）操作数；
  - 修正零参调用（`quad()`）误报与缺失首参（`frac()`/`sqrt()`）漏报诊断。

### 4.3 数学安全性、NUL 防护与缓存（消除 5× 重复计算与 Arena 泄漏）
- **绝对禁止 `U+0000` 与孤立代理项**：`glyphBox` 入口与 `.tsmf` 解码器 **MUST** 拦截 `cp == 0` 及 `0xD800..0xDFFF` 代理码点，防止任何非法路径（如 `big(sin)`、`accent(x, 123)`）向 HTML 吐出 `NUL` 截断页面。
- **反 Billion-Laughs 预算与 `.tsmf` 校验**：
  - `$.math.fn` 模板展开与 `ir.cc` / `math.cc` 所有递归过程（`copy`/`bind`/`mapLetters`/`checkRow`/`Layouter::layout`）统一受限于最大深度 `kMaxMathDepth = 64` 与单公式最大节点预算 `kMaxMathNodes = 16384`，超限立即截断并降级为报错文本；
  - `.tsmf` 加载器校验 `ScriptPercentScaleDown > 0`、规则厚度 `>= 0`、连接最小重叠 `>= 0` 与装配次数上限；`space()`/`delim()` 数值做有限值与上下界钳制。
- **每 `Session` 数学字体管理与两级生命周期隔离缓存**：
  - 将全局容量 64 的 `MathFontRegistry` 转为有上限 LRU / `Session` 绑定管理；
  - 将中间解析与试排切换至**短生命周期 Scratch Arena**（每次公式布局后立即释放），禁止再把过程暂存节点泄漏到 `Doc::arena` 或尝试把带文档局部指针/`StrRef`/`FontId` 的 `MathBox` 直接跨文档共享；
  - **Tier A（文档级持久 `MathArena` 缓存）**：在同一文档生命周期内，按 `(normalizedSrc, display, effectiveSizePx, fontSetId, mathEnvEpoch, metricGen)` 缓存不可变 `MathIR` 与文档内 `MathBox`，彻底消除单公式 5 次重复布局；
  - **Tier B（可选跨文档 `Session` 值缓存）**：仅存储**自持、无裸指针/无文档局部 ID 的序列化值**（扁平子下标数组 + 自持 UTF-8 字形串 + 字体内容哈希），键包含 `(normalizedSrc, display, effectiveSizePx, mathEnvFingerprint, mathFontContentHashes, textFontMetricKey, metricGen)`，并严格计入 `Session::budgetBytes` 预算。

---

## 5. 布局、表格、浮动与主动打印分页（`boxtree/`, `layout/`, `paginate.cc`, `paint.cc`）

### 5.1 表格与块级盒树修复
- **安全边界**：`buildBoxTree` 在对 2D `used` 占位矩阵执行任何 `resize` 之前，**MUST** 先将 `colspan`、`rowspan` 钳制至合法表格范围（如 `<= 64` 列、`<= 1000` 行及实际剩余行列），并在占位循环中校验整个 `[c, c + colspan)` 区间避免跨行跨越重叠。
- **固有尺寸 `intrinsic()` 修复**：
  - **废弃 `1e6` 魔数宽度**：图片固有宽度取图像自身像素（或合理的默认占位宽度），绝不在缩放图片或待加载占位图上乘以 `1e6` 撑爆 `auto` 表格列；
  - 代码块 `Grid` 计算真实的文本最大行宽作为 `lmx`（而非写死 `0` 压扁为 `1px`）；
  - 修复 `tracks()` 中百分比列超宽产生负 `fr` 宽度及 `frs == 0` 除零；
  - 修复 `valign`（`middle`/`bottom`）在同行所有 `rowspan` 单元格尚未敲定最终 `rowBottom` 前过早平移的时序错位（强制拆分为两步：先遍历所有在本行结束的单元格——含 `rowspan == 1` 与 `rowspan > 1`——确定最终 `rowBottom`，再统一对所有单元格执行垂直对齐平移）。

### 5.2 浮动体与行内对象修复
- `ExclusionMap::clearY()` **MUST** 使用与 `available()` 完全一致的 `gap`、`push` 与右边界 `b.xr`，杜绝缩进段落在浮动旁陷入 0 宽死循环；`ExclusionMap::place()` 使用每浮动各自的 `gap`。
- `DocLayout::pageFloat()` 与 `block()` 进入/退出时 **MUST** 使用 RAII 作用域守卫保存恢复 `keepNext`、`forceNext`、`shrinking`，防止标题孤悬页底或嵌套容器破坏缩进状态。
- 行内 `ObjKind::Math`/`Image`/`Raw` 在 `paint.cc` 与 `typeset_html.cc` **MUST** 保留其挂载的 `link`、`id`（锚点）与复制策略，确保 `#link[...][#image(...)]` 可正常点击与锚点跳转。
- `paint.cc:505` `kKind[]` 补齐 `"frame"` 并加 `static_assert(std::size(kKind) == kFragKindCount)`；`layout.cc` 处理垂直坐标与 `docHeightSu` 时做 `i64 -> Su` 溢出保护；`build.cc::boxOf` 正确跳过多余空格。

### 5.3 主动打印分页规范（Web-first + `media: paged`）
1. **统一页盒模型（Page Box Geometry Equation）与配置扩展**：
   - 在 `schema.json`、`PageSpec`、`tsr2_render_paged` 与 `print.mjs` 中建立单一几何度量真源，显式定义：
     - **物理纸张外框 `(sheetW, sheetH)`**：来自具名纸张 `page.size`（`A4`/`Letter`/`B5`）或自定义物理宽高；仅当未设 `page.size` 而走旧式 `page.width`/`page.height` 时，明确定为净正文框叠加两倍 `page.margin` 求得 `(sheetW, sheetH)`，消除引擎与 `print.mjs` 口径分歧；
     - **页边距与可打印区**：支持标量、四边或奇数/偶数装订对称 `inner`/`outer`（输出 `@page :left` / `@page :right` / `@page :first`）；`printableW = sheetW - marginL - marginR`、`printableH = sheetH - marginT - marginB`；
     - **正文净可用高度方程**：`bodyAvailH = printableH - headerH - headerGap - footerH - footerGap`；该净高度内部按序划分：`顶浮动区 + 正文流区 + 底浮动区 + 脚注分隔线 sepH + 脚注插页区`（满足加总约束且留出 Gecko 抗亚像素翻倍冗余）。
   - `media: paged` 专属块内包含的 `raw(measure: 'host')` 与 `<svg>` 盒，在执行 `Paginate` 前**MUST** 触发前置测量收敛（不得跳过直接使用假高度）。
2. **运行页眉与运行页脚（仅打印版；单行限宽与 `Paginate: Reentrant`）**：
   - 为严格守住 `Paginate: Reentrant` 契约（分页阶段不得调用 `Measure` 资源拉取），当开启运行页眉/页脚时，**在 `Emit` / `Measure` 阶段提前预发射并测量**：页眉/页脚静态槽位文本、数字字符 `0–9` 及分隔符（供 `{page}`/`{pages}` 计数拼接）、以及所有可能进入 `{section}` 眉题的章节标题候选（均按页眉/页脚专属 `FaceId` 测量并缓存进 `MetricStore`）；
   - **固定单行高度与溢出裁切策略**：页眉与页脚槽位锁定为**单行定高盒**（由字体度量预先算定，`Paginate` 阶段不可折行膨胀）；长 `{section}` 标题溢出槽宽时按单行截断/省略号处理，`{pages}` 占位按最大数字宽度预留并对齐——确保最终填充 `{section}` 或总页数 `{pages}` 绝不会改变 `headerH`/`footerH` 或触发页数震荡；
   - `Paginate` 阶段保持纯重入计算并直接装配每页页眉/页脚，支持 `skipFirst` 与章首页（`breakBefore: "page"` 或一级标题起页）抑制开关；**Web 流式版不渲染运行页眉/页脚**。
3. **脚注双端行为与超长/不可分脚注边界规则**：
   - **Web 流式版**：所有正文脚注 `^[...]` 通过 `collector`（`#notes()`）默认排在正文末、参考文献（`#bibliography`）前（含用户手动在正文放 `#bibliography()` 时自动在其前插入未安放的 `notes` 收集器）；
   - **打印分页版（稳定标识绑定 + 续页与防死循环进位）**：
     - 摒弃脆弱的源码 Span 包含判定（`paginate.cc:110`），由 `Resolve` 为每枚正文/页浮动体内的脚注引用传递稳定 **`markerId` / `floatId`**，使脚注精确绑定到引用它的流动盒或页面浮动体，随浮动体一并落地到目标页底（不再丢到末页越界）；
     - **正常与可拆长脚注**：若能完整容下，标记所在行、分隔线与全篇脚注同页落底；若长脚注与标记合计超出 `bodyAvailH` 但脚注可按行拆分，**MUST** 至少保留标记所在行 + 分隔线 + 脚注首片段（满足孤寡行底限）在引用页，剩余片段平滑延续至下一页底部（且早于后页新脚注）并保证后续逐页前向推进；
     - **不可分超大脚注（`markerLineH + sepH + firstFragH > bodyAvailH`）**：若当前页已有其他内容，先将标记行推入下一页尝试；若当前页本为空白且单条仍超净高，允许首片段溢出现有盒底边（或强制推进且发出 `footnote-overflow` 警告），**严格保证分页循环单调前进绝不死锁**。
4. **跨页控制修复**：
   - **多行表头（`header >= 2`）**：表头内部各行之间默认强制 `PenTier::KeepWithNext`（或整体不可切分），防止续页重复整组表头后再把部分表头行画第二遍；
   - **跨页边框（`kPagedFrame`）**：同步减去浮动空洞回退偏移 `- rem`，按 `[flowShift, flowShift + flowH)` 严格裁切边框渲染盒避免盖住页眉、顶/底浮动与脚注，并按原文档顺序归入所属 `.tsr-band`；
   - **浮动队列防挤爆**：`carriedH > H` 时多张页浮动分多页逐张排出；不因 `stable_sort` 把旁置浮动插进标题与 `KeepWithNext` 首行之间造成孤标题；正确核算移除浮动体后的真实高度并对齐检查 `keep-violated`。
