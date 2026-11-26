# Spec 03: 文档模型、样式级联与语义解析规范

> 本规范消除 `OpBuf` 摄入安全隐患、样式系统字段丢失、规则级联性能瓶颈、`Resolve` 与 `SoftBreak` 相位倒置，以及语义引擎/多语言区域边界缺陷。

---

## 1. 加固 `OpBuf` 二进制摄入与 `Model` 不变量（`ops.cc`, `model.cc`）

1. **节点类型与属性校验**：
   - `MAKE_NODE` **MUST** 拒绝 `Kind::doc`（仅限根节点）与 `Kind::text`（仅能由 `MAKE_TEXT` 生成），消除 `declare.cc` 对 `raw.strings[0]` 的堆越界读与无文本子树的非法结构。
   - `readArg` 对 `ArgK` varint **MUST** 校验值域 `< ARGK_COUNT`（严禁 `u64 -> u16` 截断回绕）；`STYLE_POP_TO` **MUST** 校验栈高度范围；`SPAN`/`AT`/`DECL` **MUST** 校验 `u64` 不溢出 `u32` 且满足 `s <= e`。
   - 所有浮点参数（含 `Dom::Ext` 与 `Op::DECL`）**MUST** 检查 `std::isfinite()`，拒绝 `NaN` / `±Inf` 进入 `jsonDump` 或数学转换。
   - `Op::RAWMAP` **MUST** 校验映射单调性及当 `cooked == 0` 时 `raw == 0`，杜绝 `softbreak.h` 无符号下溢。
2. **表冻结与 `Op::AT` 语义一致性**：
   - 解码主表完成后冻结 `r.strings`（错误合成消息改用独立字符串表或预置常量，防止后续算子引用超出 `nStrings` 的下标）。
   - `applyDelta`、`ArgK::style`、`ruleOf`、`dataPart` 与子元素检查 **MUST** 统一解引用 `Op::AT` 的 `alias`，消除使用 `AT` 时静默丢失样式或绕过无子 `styled` 校验的漏洞。
3. **严格的拷贝总预算**：
   - `Inst::copy` **MUST** 同时对排队任务总数（`Pending` 队列）与已分配 `ContentNode` 总数实施统一硬上限（总节点数不超过预算阈值，超出预算直接丢弃排队并报错，不再为百万队列元素逐个分配 `limitNode`）。
4. **$O(1)$ 运行状态更新与模板/跨源支持**：
   - `Op::DECL` 用递增计数变量取代对 `r.sched` 的全量扫描（从 $O(D \cdot E)$ 降至 $O(1)$），同时支持 `decl_mark` 逻辑占位标记，使 `Inst::copy` 在前序遍历捕获正文时仍能精确按原书写顺序推进位置 `DECL` 纪元（见 `02 §1.2`）；
   - `OpBuf` / `ContentNode` 维护轻量 `SourceId` / `(originSpan, callSiteSpan)` 侧表，支持 `.tsm` 模板与 `ctx.parse` 精确诊断与选区回溯；
   - 样式栈元素直接保存当前复合状态快照，使 `STYLE_POP_TO` 从 $O(\text{depth})$ 重放降至 $O(1)$；
   - 提升声明去重改用哈希集合（消除 $O(D^2)$）。

---

## 2. 树规范化（`normalize.cc`）

1. **透明容器与拼接重扫**：
   - `blockSeq` **MUST** 按递归缓存后的 `effLevel(k)` 判定是否块级序列，使 `seq[seq[para]]` 与 `seq[styled[para]]` 正确打平；
   - `spliceBlocks` 拼接进父级的节点**MUST** 完整重新经过空段清理、`N2`/`N3` 与 `splitPara` 检查，消除误报 `block-in-inline`。
2. **`splitPara` 完整性**：
   - 当首子节点为块级元素导致原 `para` 拆段时，**MUST** 将原 `para` 的 `label`/`role`/`class`/`ext` 属性转移至首有效产出块而非丢弃，并正确设置 `cont` 标记与 `kPropsUnset` 以便后继段落触发 `{kind: "para", cont: true}` 样式规则。
   - 拆分文本时严格守卫 `end >= start`。
3. **匿名段落（N4）与代码块插槽**：
   - N4 提升匿名行内子节点创建包装 `para` 时，**MUST NOT** 把首个子行内节点（如行内 `code` 或 `*strong*`）的局部 `style` 拷贝成整段 `para->style`（应以父上下文基准样式创建后再跑 `settleMade`）；
   - `codeblock` 虽为不透明正文，但**MUST** 正常遍历规整其 `slot="margin"`（侧栏注释）与 `slot="tag"` 子树。

---

## 3. 统一且高速的样式级联系统（`cascade.cc`, `props.gen.h`, `style.h`）

### 3.1 统一 `Styling` 与 `NodeProps`
- **消除 `STYLE_PUSH` 丢块属性**：`STYLE_PUSH` 生成的样式作用域**MUST** 同时承载并向下传播所有可继承块级属性（`parIndent`、`parAlign`、`parHyphenate`、`parSingleLine`、`listMarker`、`snapKerning`、`sidecarFrac`、`contIndent`、`codeOverlays`、`parHang`、`parHangAfter`、`breakerTolerance`、`breakerStretch`），与 `Kind::styled` 行为完全一致。
- **补全 `Cascade::reenter` 全量 20 字段**：重入式样式派生（用于提升脚注、克隆 TOC/LOF/LOT 标题）**MUST** 完整传递全部 `Styling` 字段（补齐遗漏的 `features`、`punct`、`space`、`wrap`、`autospace`、`hyphens`、`overflowWrap`、`classes`），同时把 `ArgK::class_` 并入 `n->scope`。
- **绝对优先级与数值安全**：
  - `force: true` 的宿主强制规则 **MUST** 在所有作者 `own` / `scope` 增量**之后**最后叠加以保底线；
  - `reenter` 计算相对字号比例时 **MUST** 拦截 `b.sizeMul == 0` 除零，`canonicalize()` 同时规范化 `±Inf` 与 `NaN`（统一钳制在合法区间）。

### 3.2 选择器准确度
- **匹配 Schema 默认属性**：`Cascade::matches` 与 `Registry::classify` 当节点未显式写出某属性时，**MUST** 回退读取 Schema 定义的默认属性值（如 `heading.level = 1`、`list.ordered = false`、`list.start = 1`），保证 `defaults.json` 规则生效；同键多属性取值与 `attr()` 统一取首项。
- **失败关闭（Fail-closed）与精准角色**：
  - `matchWhere` 遇未知属性名时设为永不匹配哨兵，严禁空匹配变成全局通配符；
  - `NodeView::depth` 拓宽为 `u16` 且在 `materialize` 构建视图时传入真实深度（不再固定写 `1`）；
  - 修复图注 `role = "caption"` 启发式，禁止把图内嵌的 `quote`/`list` 内段误标为图注。

### 3.3 保词法作用域的级联索引化与性能重铸（消灭 $O(N \times R_{\text{doc}})$）
- **基规则按 `Kind` 分桶**：基础/宿主静态规则 `base_` 继续按目标 `Kind` 索引（`byKind_[kind]` 与通配桶按源码顺序归并），不对 `Kind::text` 叶子扫描非文本规则；
- **动态规则 `ext_` 严禁使用全局扁平 `Kind` 桶**：由于动态规则 `ext_` 是按执行栈建立的父链词法环境树（`RuleEnvNode::parent`），全局扁平桶会把已弹出的兄弟分支规则泄漏到错误子树。v2 在每个 `RuleEnvNode` 上改用：
  - 紧凑 **`kindMask` 128-bit 祖先汇总位掩码**（覆写自底向上可匹配的所有 `Kind` 及通配位——若节点类型既未置对应 `Kind` 位也未置通配位，仅凭 1 次位运算直接跳过整条 `ext_` 链）；
  - **`prevSameKind` / `prevWild` 词法父链跳指针**，按 `RuleEnvId` 声明顺序从当前环境向前双指针归并匹配，**100% 保持词法作用域边界与声明优先级**。
- **零堆分配匹配与位掩码更新**：
  - `Cascade::matches` 的 `where` 匹配改为零堆分配整数/视图比对（消除每节点 `std::string` + `vsnprintf`）；
  - 用 **128-bit 变更属性位掩码** + 紧凑待应用属性记录替换每匹配节点清零 896 字节 `array<..., 112>` 并扫满 112 次的做法；
  - 声明表直接从内存 `JsonValue` 加载入 `Registry`，废弃序列化成文本再受 32 层上限重新解析的往返过程。
- **必测夹具**：补充兄弟作用域交叉隔离子树、通配/具名 `Kind` 交错声明、以及动态生成节点叠加宿主 `force: true` 规则的单测夹具。

---

## 4. `Resolve -> SoftBreak` 相位重排与标题延后摘录（`softbreak.cc`, `index.cc`）

1. **管线阶段后移与句柄保留（消除反向依赖失配）**：`resolveSoftBreaks` 移至 `Resolve` 阶段完成后独立成阶（参见 [00-overview-and-roadmap.md](./00-overview-and-roadmap.md) §3）：
   - 原 `index.cc` 在物化之前就把未处理软换行与未展开 `@ref` 的原始标题/表行文本拷入字符串槽位，单靠 `SoftBreak` 之后更新 `Instance::title` 无法回写已被 `@ref(form: "title")` / `#toc()` 复制出去的槽位字符串。v2 规定三步协作：
     a. **`Resolve/index`**：保留 `Instance::titleNode` 与 `Row::node` 树节点句柄，不提前冻结供物化使用的最终纯文本；
     b. **`Resolve/materialize`**：消费标题的引用与收集器（`@sec(form: "title")`、`#toc`/`#lof`/`#lot`/`#glossary`）直接从 `titleNode` 在**标题引用防环守卫**（Visited Set + 深度 `<= 32 -> ref-cycle`）保护下克隆并展开富文本子树，使展开结果与正文一起进入后续 `SoftBreak`；
     c. **`SoftBreak` 后运行 `refreshExcerpts`**：在全树与克隆目录标题均完成软换行清洗后，从规范化+解析后的内容节点统一计算并写入最终 `Instance::title` / `Row::bodyText`，供 `docinfo` / `labels` / `contents` / `references` 使用。
   - `products.def` 同步将 `tree`、`index`、`semantic`、`references`、`docinfo`、`labels`、`contents` 设为依赖 `Stage::SoftBreak`；`Doc::ingest()` 推进至 `SoftBreak`。
   - **回归门禁**：必测“多行 CJK 标题内含 `@ref`”夹具（校验标题正文、`@sec(form: "title")`、`#toc()`、`labels` 与 `contents` 四处文本完全一致）以及互引标题环路夹具。
2. **正文与插槽覆盖完整**：
   - 显式保留 `styles.get(n->style).space == SPACE_PRE` 内的换行符；
   - **MUST** 在合并行尾软换行时同步清除所有配对的 `\r`（彻底解决 CRLF 下残留 `'\r'` 字节的问题）；
   - 连续相邻空白（如 `"中文 \n中文"`）折叠为单空格，防止双空格；
   - 同步遍历 `codeblock` 的 `slot="margin"` / `slot="tag"` 与展开后模板节点。

---

## 5. 语义引擎、编号器与国际化规范（`elements/`, `semantic/`）

### 5.1 内存安全与防 DoS 硬限
- **克隆节点实例保底（消除空指针崩溃）**：在 `materialize.cc` 多次渲染同一带表收集器（如两处 `#bibliography` 或多 `refsection`）执行 `deepClone(x)` 时，**MUST** 为克隆子树中的流/替换站点节点同步建立或继承 `Instance` 映射（或复用源节点解析后副本），严禁向 `walk()` 传递带 `cls` 却无法查到 `instanceOf(k)` 的悬空指针。
- **模板引用防环**：`resolveRef` **MUST** 维护当前激活解析标签栈（Visited Set + 深度上限 `<= 32`），遇到循环引用（如自定义 `ref` 模板自引用 `ref("a")`）立即截断并产出 `ref-cycle` 诊断，严禁无限递归爆栈。
- **计数器与编号器硬边界**：
  - 限制 `CounterDef::depth <= 16`、`withinDepth <= 16`，`declare.cc` 检测 `within` 引用环路（避免 `numbering.cc` 计数重置递归死循环）；从 JSON/EXT 读入数值转为整数时**MUST** 检查范围并显式拒绝/钳制 `NaN`/`Inf`/溢出；
  - 星号重复计数 `numbering: "*"` 与 `Additive` 模式输出长度上限 **MUST** 设为 `<= 64` 字符（超过退回阿拉伯数字展示并报诊断），杜绝单节点分配数 GB 内存；
  - `Mat` 展开（含 `deepClone`/`lift`）、节点克隆与 `checkDeclarations` 优先改用显式迭代工作栈（共享深度上限 `<= 64`），适配 WASM 小栈。

### 5.2 语义行为精确修复
- **内置术语表 `dterm-item` 完整修复**：同时修复两处脱节——(a) 在 `codegen` / `slotOf` 中将 `SugarId::termpart` 映射为 `slot="term"`，使 `elements.json` 的 `"title": {"part": "term"}` 能正常提取 `in.title` / `in.titleNode`；(b) `index.cc` 对绑定 `table` 的 `Labels::User` 类（即使无显式 `<label>`）同样基于 `row-key` 或首行术语文本生成稳定行键并写入 `ix.rows`，使内置 `#glossary` 彻底可用。
- **参考文献与引用隔离**：
  - `Binder::visit` 跳过尚未被引用的 `bibentry` 内部引用/脚注扫描，防止未引用书目偷抢 `[1]` 序号或产生幽灵脚注回链；
  - `cited: "cited-then-all"` 渲染期间**MUST NOT** 污染共享 `e.counters.keyOrder` 状态，确保同一文档内后续 `cited: "cited"` 目录只列实际引用项；`resolve.cc` 同步处理 `refsection` 局部范围的 `Row::ordinal`；
  - 混合引用组 `@[fig1, smith]` 按逐项类别解析，不因同组含文献键而把普通交叉引用毁成 `[??, 1]`；
  - `cloneTitle` 生成目录条目时剥离内层 `<a>` 标签避免 HTML 嵌套 `<a>`，使用 `k->style` 语言且不重复发 `ref-*` 诊断。
- **声明覆写与诊断修正**：
  - `declare.cc` 允许收集器 `"compress"` 字段；`$.element(..., { numbering: "never" })` 不再误注入 `display: true`（阻止无编号标题前冒出多余 `" "`）；`Loader::collector` 使用 `"like"` 时清空基类的 `classes`/`cite` 列表再覆盖；
  - `outline()` 尊重 `C.hasEmpty`/`C.empty`；`numbering.cc` 对 `enterScope` 应用 `CounterDef::start` 并在省略 `numbering` 的嵌套 `olist` 重置 `pattern_`、夹紧 `ev.step <= d.depth`、对计数字符提供转义机制；
  - `detectDocumentLang` 按可达 `EMIT` 节点采样，跳过注释与全部代码文本，不被空白字符消耗预算；
  - `checkDeclarations` 按正序遍历文档且跳过已被后续声明覆盖的旧声明。

### 5.3 跨文档 Manifest 与 CLDR 区域回退
- **Manifest 统一上限**：`decodeLabelManifests` 接受与 Schema 一致的 **512 字节** label（修复 256 字节误拒绝导致的整项目崩溃），采用流式分块或提升读取上限（如 `>= 16 MB`）替代 1 MB 限制，显式区分 `K::Marker` 与 `K::Instance` 锚点，并不对 scoped/within 计数器误加 `project.starts`。
- **CLDR 区域链修复**：
  - `localeChain` 构造时先查原始区域名与 `locale.json` `parents` 表（如 `"en-GB" -> "en-001" -> "en"`），**再**做 Likely Subtag 展开，确保 `parents` 表可达且区域字典不丢失；
  - `terms.cc` 匹配用户 `$.locale(tag, ...)` 时精确匹配规范化区域而非无条件最大化同化（`zh-SG` 不再误继承 `zh-CN` 的局部覆写，同时避免 `en` 包重复插入）；
  - `locale.cc` 接入并读取 `$.locale(tag, { hyphenate })`。
