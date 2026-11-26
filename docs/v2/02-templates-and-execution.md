# Spec 02: 模板系统、执行模型与双档安全规范

> 本规范定义 LaTeX/Typst 级 `#template` / `#use` / `#export` 模板系统、4 级配置与主题 Token、无泄漏 `AsyncFunction` JS 执行器，以及 **Trusted JS** vs **Safe Static** 双档安全边界。

---

## 1. 模板与宏包双层模型

### 1.1 概念分工

| 语法 | 角色类比 | 作用域与生命周期 | 典型用途 |
| --- | --- | --- | --- |
| `#template(spec, opts?)` | LaTeX `\documentclass` + `\maketitle` / Typst `#show: doc.with(...)` | **两阶段**：先立即执行 `setup(ctx, opts)`；随后在捕获帧收集剩余正文作为 `body`（含样式栈底线与位置声明 `epoch` 保真）；到达文档末尾时由内向外执行 `layout(body, ctx, opts)` 包裹整篇。 | 论文/书籍/期刊/博客全局版式、封面标题摘要、目录、文末注置底、参考文献收尾、运行页眉页脚与纸张预设 |
| `#use(spec, opts?)` | LaTeX `\usepackage` / Typst `#import` | **单阶段**：仅在调用点执行 `setup(ctx, opts)` 并可向局部注入导出的变量/函数；**不包裹**后续正文。 | 定理环境包（`tsm:theorems`）、自定义数学宏集合、领域代码高亮器/宏 |

### 1.2 统一导出契约（支持 `.mjs` 与 `.tsm` 原生编写）

一个模板包无论由 JS 模块编写还是由 `.tsm` 文件编写，在运行时均规范化为同一 `TemplateDef` 对象（`setup` 与 `layout` 签名全规范唯一统一）：

```ts
interface TemplateDef<Opts = Record<string, any>> {
  kind: 'template' | 'package';
  name: string;
  // 0. 模板选项默认值（先于 settings/setup/layout 与传入 opts 浅合并）
  defaults?: Partial<Opts>;
  // 1. 声明模板级默认设置（受限于允许模板覆盖的白名单设置键，见 §2）
  settings?: Opts | ((opts: Opts, meta: FrontMatter) => SettingsDoc);
  // 2. 声明需要加载的 Webfont 与 .tsmf 数学字体
  fonts?: FontDecl[] | ((opts: Opts) => FontDecl[]);
  // 3. 声明设计 Token（严格限定为 --tsr-* 自定义属性安全值，禁止原始 CSS 注入）
  tokens?: Record<string, string> | ((opts: Opts) => Record<string, string>);
  // 4. 前导阶段：在正文执行前注册元素、计数器、样式规则、数学符号、宏/区域
  setup?: (ctx: { $: DollarApi, std: StdApi, meta: FrontMatter }, opts: Opts) => void | Promise<void>;
  // 5. 仅 template：文档结尾包裹整篇正文（多模板按栈由内向外叠加）
  layout?: (body: ContentNode, ctx: { $, std, m, meta }, opts: Opts) => ContentValue | Promise<ContentValue>;
  // 6. 仅 package（可选）：向调用方暴露的具名宏包导出（供 const { ... } = #use(...)）
  exports?: Record<string, unknown>;
}
```

#### 形态 A：JS 模块编写（`.mjs`）
使用标准助手 `defineTemplate(def)` / `definePackage(def)`，默认导出该定义对象，同时支持导出命名宏包资源（`fences`、`macros`、`providers`、`exports`）。

#### 形态 B：`.tsm` 原生编写（`#export`）
模板作者可以直接使用熟悉的 `.tsm` 标记 + `#[...]` 表达式内容字面量编写模板，无需手动拼接 JS `std.*` 数组或字符串（下方示例 **MUST** 作为可执行黄金夹具与等价 `.mjs` 版本并存对拍）：
```tsm
// my-paper.tsm
#export template({
  name: "my-paper",
  defaults: { lang: "zh-Hans", toc: true },
  settings: (opts) => ({
    doc: { lang: opts.lang, baseSize: 16, leading: 1.6 },
    cjk: { punctCompress: "book" },
    page: { size: "A4", margin: "25mm" },
  }),
  tokens: { "--tsr-accent": "#1d4ed8" },
  setup({ $ }, opts) {
    $.element("theorem", { counter: { within: "section" }, supplement: { "zh-Hans": "定理", en: "Theorem" } })
    $.set({ kind: "heading", level: 1 }, { breakBefore: "page", keepWithNext: true })
  },
  layout: (body, ctx, opts) => #[
    #!group(role: "title-block")
    = #(opts.title)
    #if (opts.abstract) [
      #!group(role: "abstract")
      #(opts.abstract)
      #group!
    ]
    #group!

    #if (opts.toc) [ #toc() ]
    #body

    #if (opts.bibliography) [ #bibliography(opts.bibliography) ]
  ],
})
```
同样支持 `#export package({ name, defaults, setup, exports })`。

**`.tsm` 模板编译、调用位置、正文捕获语义与隔离规则**：
- **前置调用位置约束**：`#template(...)` **MUST** 写在顶层且位于正文档实质内容之前（允许先导 `#let`/`#use`/`$.doc` 声明）；若在已输出顶层内容块之后或嵌套在区域/列表内调用 `#template`，编译器与运行时发出诊断且拒绝包裹前序孤立块（多 `#template` 连写允许）。
- **正文捕获语义、样式栈底线与位置声明 `epoch` 保真（P0 契约）**：
  由于 C++ `model.cc` 在消费 `Op::EMIT` 时绑定当下样式/规则环境并按先前 `EMIT` 数推进位置 `DECL` 纪元，简单的“缓存节点 ID + 文件末统一退栈”会破坏正文中途 `$.set` / `$.math.op` 语义并允许正文误退模板规则。v2 正文捕获严格规定：
  1. **样式栈底线 `minStackHeight`**：进入模板捕获帧时将 `floorHeight = styleStack.length` 压栈；正文中调用 `$.style.popTo(h)` **MUST** 钳制到 `Math.max(floorHeight, ...)`（若 `h < floorHeight` 报 `style-underflow`），禁止正文弹掉外层模板规则；
  2. **捕获体内作用域随发随包**：处于捕获帧中时，正文中发出的 `$.set`/`$.style.push` 不延迟到 EOF，而是将捕获序列内其后的兄弟正文节点即时包裹进作用域 `KIND.styled` 容器（同时承载 `Styling` 与可继承 `NodeProps`，见 `03 §3.1`）；退出捕获帧时样式栈强制回弹至 `floorHeight`，防止正文局部变量规则泄漏进 `layout` 后续区域（如 `#notes()`/`#bibliography`）；
  3. **位置 `DECL`（`decl_mark`）逻辑顺序保真**：捕获体内部出现位置声明（`$.math.op`/`$.math.sym`/`$.element` 等）时，在当前捕获序列位置插入零渲染占位标记 `decl_mark`，C++ `model.cc` `Inst::copy` 按最终文档 `EMIT` 前序遍历到 `decl_mark` 时才递增 `inst.epoch`，保证正文中途声明只作用于其后的正文节点，既不提前污染封面标题块，也不在多重模板展开中错位；
  4. **`layout()` 异常兜底与单消费规则**：若 `layout()` 执行抛错，运行时恢复 `styleStack` 至 `floorHeight`、发出 `script-error` 诊断，并直接将捕获的 `body` 原样输出避免整篇内容丢失；`#body` 在单层 `layout` 中限消费一次（重复引用报诊断）；
  5. **必测夹具**：CI 必须包含双层叠加 `#template(T1)` + `#template(T2)` 且正文两段之间穿插 `$.set` 与 `$.math.op` 的回归测试，以及 `layout()` 抛错的异常兜底测试。
- **跨源 `SourceId` 与安全缓存键**：`.tsm` 模板文件先经引擎编译为独立 `LowerProgram`（其内嵌 `#[...]` / `[...]` 直接编为字节码，保留精确模板源码 Span）并授予独立 `SourceId != 0`。宿主按 `(urlOrId, contentHash, PROGRAM_ABI, compilerVersion, compileAffectingOptionsHash)` 缓存编译好的 `TemplateFactory`，并在隔离作用域中运行其 `setup` 与 `layout`（防止与正文 `#let` 串扰）；前端 HTML 中源自模板的节点标记 `data-syn` 或映射回调用点 `callSite`（不将模板 byte 偏移减去宿主文档 `srcBase`），诊断同时汇报 `origin` 文件位置与 `callSite`。
- **`trust: 'safe'` 模式下白名单模板与递归纯数据校验**：当文档启用 **`trust: 'safe'`**（参见 §4）时，**文档自身禁止执行任何 JS 孔洞**，但**内置 `tsm:*` 与宿主预注册的信任模板工厂自身被允许正常执行其 `setup`/`layout`**——且在调用任何信任模板前，校验器**MUST** 对传入 `opts` 中含有的每个 `#[...]` / `[...]` / `{...}` **所有后代节点**执行递归无脚本校验（阻止嵌套 JS 孔洞绕过），模板也必须使用 `ResourceLocator` 对 `opts` 路径做越权拦截（如 `opts.bibliography` 不得读出授权根目录，`opts.title` 不进 `#raw`）。
- **防环导入**：解析链跟踪已激活模块栈，禁止循环 `#template` / `#use` 导入（精确报 `use-cycle` 诊断）。

### 1.3 多个 `#template` 叠加规则
若文档依次书写：
```tsm
#template(T1, o1)
#template(T2, o2)
正文...
```
1. `setup` 与 `settings`/`tokens`/`fonts` 按声明顺序应用：**后者覆盖前者**（`T1 < T2`）；
2. `OpBuf` 捕获帧呈栈结构：`T2.layout(正文)` 先于内层执行，其输出再作为 `body` 传给 `T1.layout(...)`（与 Typst 多重 `#show:` 数学等价）。

### 1.4 内置 `tsm:*` 模板目录
引擎与运行时内置以下开箱即用的标准模板与宏包（支持 Safe Static 模式纯数据调用）：
- `tsm:article`：现代网页长文与技术博客默认模板（标题/副标题/日期/作者、可选摘要与目录、文末 `#notes()` 置于 `#bibliography` 之前、优雅打印分页）。
- `tsm:paper`：学术论文模板（双语摘要、关键词、定理体系、公式编号、交叉引用与参考文献、A4/Letter 打印页眉页脚）。
- `tsm:book`：长篇书籍模板（章节 `breakBefore: "page"`、章首页抑制运行页眉、偶数/奇数装订镜像边距、图表目录 `#lof()`/`#lot()`）。
- `tsm:note`：紧凑笔记/讲义模板。
- `tsm:theorems`（宏包）：预设定义/定理/引理/推论/证明语义元素与编号。

### 1.5 Front Matter 集成
当 `source.frontMatter: true` 开启时：
- 解析结果写入只读对象 `$.meta`；
- 若文档未显式调用 `#template(...)` 且宿主策略允许 `frontMatter.template`（或在静态站配置中映射），宿主或前置驱动自动应用 `$.meta.template` 并把 `$.meta` 作为默认 `opts` 传入模板。

---

## 2. 4 级配置与设计 Token 优先级系统

### 2.1 优先级阶梯（低 → 高）
```
EngineDefault  <  TemplateDefault  <  DocSetting  <  HostOverride
```
1. **`EngineDefault`**：编译入引擎的默认排版参数。
2. **`TemplateDefault`**：由 `#template` / `#use` 发出的 `Op::SETTING` / `Op::FONT` / `Op::TOKEN`。
3. **`DocSetting`**：文档内部通过 `$.doc(...)` / `$.style` / `$.set` 显式声明的设置。
4. **`HostOverride`**（含 **`HostOnly`** 独占域）：宿主 API 传入的运行时覆盖。以下键 **MUST** 仅归宿主掌控（模板与文档不得篡改）：
   - `host.width`、`host.dppx`、`host.loadedFaces`、`host.epsilonSu`
   - `project.*`、`render.idPrefix`、`source.frontMatter`、`a11y.*`、`policy.*`
   - 任何模板声明上述 `HostOnly` 键时，在 `Ingest` 阶段发出 `setting-ignored` 警告并忽略。

### 2.2 新增与加固二进制协议操作（`ops.def`）与层级存储
v2 新增 3 个经 Schema 严格校验的 Op（并在 `Doc` 与 `forkInto` 内拆开存储 `hostCfg_`+`hostMask_`、`templateCfg_`+`templateMask_`、`docCfg_`+`docMask_`，然后按 `§2.1` 优先级归并，**严禁 `Ingest` 时 `Op::SETTING` 覆盖宿主提前传入的 `HostOverride`**；宿主显式下发的键即使恰好等于当前生效默认值也**MUST**在 `hostMask_` 置位以便 `forkInto` 后继续压制下层覆盖）：
- **`Op::SETTING(tier: Template|Doc, jsonPatch)`**：在 `Ingest` 阶段由 `applySettings` 统一校验域值并写入对应层级配置；**明确拒绝**所有 `HostOnly` 键以及影响 `Compile`/`Execute` 阶段的键（如 `source.frontMatter`），此类键仅能由宿主在编译前设置。
- **`Op::FONT(family, src, weight, style, role, metricsUrl?)`**：文档/模板声明所需字体，经 `Execute` 阶段写入 `pendingInputs.fonts` 并在 **`Ingest` 之前**由运行时预先加载（已缓存的 `.tsmf` 立即作为 `inputs.mathFonts` 并入首轮 `Ingest`，未缓存的远端 `.tsmf` 允许首轮先以回退度量绘出渐进语义首屏，拉取完毕后通过免重执行的 `tsr2_doc_fork` 热重排替换，不违反 `Doc::setInput` 不得晚于 `Ingest` 的不变量），同时进入静态导出资源清单。
- **`Op::TOKEN(name, value)`**：仅允许 `--tsr-[a-z0-9-]+` 命名；`value` 经严格 CSS 值词法白名单校验（拒绝 `;`、`{`、`}`、`/*`、`*/`、`@`、`url(...)`、`expression(`、`\` 等注入向量），渲染时**严格限定在当前文档根容器**（`.tsr-doc` / `#tsr-root` / `[data-tsr-print="root"]`）上的 CSS 自定义属性，**严禁写入全局 `:root` 导致同页多文档相互覆盖**。

### 2.3 打印页眉 / 页脚配置（与 Web 脚注的分工）
`page.header` 与 `page.footer` 作为标准模板/宿主设置，严格遵循：**仅在 `media: paged`（打印/分页输出）生效，Web 流式阅读版自动忽略**：
```ts
page: {
  size?: 'A4' | 'Letter' | 'B5' | { width: string, height: string },
  margin?: string | { top: string, right: string, bottom: string, left: string }
         | { top: string, outer: string, inner: string, bottom: string }, // 对称装订边距
  header?: HeaderFooterSpec,  // 打印运行页眉：left / center / right + skipFirst + skipChapterStart
  footer?: HeaderFooterSpec,  // 打印运行页脚：支持 {page} / {pages} / {section}
}
```
- **脚注（`^[...]`）分工写死**：
  - Web 流式版：默认置于 `#notes()`，位于 **正文与 `#bibliography` 之间**（保留悬停预览与双向跳转）；**即使用户在正文内部手写了 `#bibliography()` 而未显式放置 `#notes()`，模板/收尾默认规则仍会自动将未放置的 `notes` 收集器插入首个 `#bibliography()` 之前**（除非关闭 `autoNotes` 或作者在其他位置显式放置了 `#notes()`）；
  - 打印分页版：自动从流尾剥离并同步排版于**引用所在页底部**（位于正文下、运行页脚上方）。

---

## 3. JS 执行引擎重构（消灭 V8 ESM 泄漏与 `LowerProgram` 隐患）

### 3.1 `AsyncFunction` 孔洞执行器（取代每按键动态 `import()` 并保证词法等价）
- **废弃机制**：禁止再把每篇文档的编译后孔洞代码写成 `URL.createObjectURL(blob)` 或临时文件并通过 `import()` 加载（v1 中这导致每次按键和每次 `isolateSyntax` 二分查错都在 V8 全局 ESM 注册表永久泄漏模块字节码与内存）。
- **v2 严格词法 `AsyncFunction` 模型**：
  1. C++ `codegen.cc` 将文档全部孔洞函数与顶层代码生成带 `"use strict";` 声明的隔离 JS 函数体，外层包装为单一 `AsyncFunction(__rt, $)`；保留完整的词法 `let`/块级遮蔽（`#let n = n + 1`）、提升绑定与 `const { ...usedStd } = __rt.std;`（**不使用** `with` 或“裸标识符查 `__scope`”）。当存在 `ctx.parse`/`m.parse` 可达调用时，为当前可见 `#let` 变量生成只读 Live-Binding Getter 映射闭包传给片段求值器。
  2. 函数退出后**不进入 V8 全局 ESM 模块注册表**，所有执行器自持缓存均严格设界（`compiledFnCache` LRU `<= 16`，`knownGood` `<= 20,000`，且每次执行结束不向闭包泄漏先前的 `ExecContext`/`OpBuf`）。
  3. **`isolateSyntax` 严格同上下文隔离**：当出现语法错需隔离时，**MUST** 使用与正常执行完全相同的严格 `AsyncFunction` 外层包装模板（仅将可疑分片替换为合法占位符 `null` / `__rt.syntax(i)`）进行二分编译，确保保留 `async`/`await`、`"use strict"` 与跨分片重定义冲突检测（不再用裸同步 `new Function(piece)` 破坏语义），压缩 `syntax` 编辑态延迟的同时保持诊断精确一致。
  4. **词法等价测试门禁**：CI 必含 `await`、同块/跨块变量遮蔽、二次赋值、跨分片重复 `let` 声明及 `ctx.parse` 实时读取 `#let` 变量的对拍用例。
- **静态模块仍用 `import()`**：仅对经 `ResourceHost` 预解析、可信或按不可变版本/完整内容校验的外部 `.mjs` 模块使用缓存的静态 `import()`（Safe 模式下禁止动态 URL 二次读取，见 §4.2）。

### 3.2 `LowerProgram` VM 安全与一致性（`lower.mjs`）
1. **边界安全**：`Lowering.u()` **MUST** 在每次读取前检查 `this.p < this.b.length`，截断输入立即抛出明确解码错误，严禁陷入 `undefined < 128` 无限循环；`decodeProgram` 严格拒绝超 32-bit 溢出 varint；修复有符号右移 `>> 1` 为无符号 `>>> 1`。
2. **异步 PC 隔离**：`callHole(f, nk, true)` 中禁止同步/异步子调用共享篡改同一个可变 `this.p` 状态字段，改用显式子游标或逐帧捕获偏移，保证异常提前返回时程序计数器不串扰。
3. **独立片段错误**：`m.parseMany` 中某个片段解析失败 **MUST** 独立记录错误或回退，禁止阻塞污染同一批次其余片段。

### 3.3 `stdlib.mjs` 拆解与执行安全修复
- **拆分架构**：将当前 1,424 行巨型 `createStd` 闭包拆分为无状态纯辅助模块（样式 coercer、选择器 coercer、声明行编译器、`table`/`verbatim` 切片器）+ 轻量文档级 `ExecContext`，减少每次按键的闭包分配。
- **消灭原型链查表漏洞**：`STYLE_KEYS`、`STYLE_FLAGS`、`KIND`、`ARGK`、`DECLS`、`ALIGN`、`std` 方法表、`languageOf`、`policy` 覆写与 `settings` 合并 **MUST** 全部使用 `Object.create(null)` 或 `Map`/`Object.hasOwn()`，彻底消除 `__proto__`/`constructor`/`toString` 键引发的静默损坏与原型污染。
- **修复已知运行时漏洞**：
  - 异步构造器返回 Promise 后，等待结果期间仍**MUST**正确应用节点自带 `style` 选项（修复 `stdlib.mjs:746` 异步丢样式）；
  - `$.element()` 构造器正确调用 `withOwnStyle`；
  - `$.fence` 与 `$.macro` 执行同样受限于样式栈快照回滚与递归深度上限（`depth < 64`）；
  - 异步钩子回调内的 `[CONTENT]()` / `[Symbol.iterator]()` 异常被 `fail(e)` 完整捕获并恢复样式栈高度；
  - `m.parse` 片段求值作用域查表（`ownOrStd`/`lookup`）强制 `Object.hasOwn` 校验，禁止通过 `.constructor` 逃逸访问 `Function`；
  - `std.node` 严格校验 `ext` 为 PlainObject，防止 `ext: null` 崩溃。

---

## 4. 双档安全模型与资源隔离规范

> **正交字段命名契约**：执行信任级别固定使用 **`trust: 'trusted' | 'safe'`**，输出格式预设固定使用 **`profile: 'page' | 'feed'`**（两者正交，形成完整 `2 × 2` 矩阵，禁止再复用 `profile` 字段承载安全策略）。宿主选定的 `trust` **MUST** 贯穿 `compile -> execute -> m.parse (fragments) -> template loading -> renderTsm -> exportStatic -> 浏览器水合` 全链路透传。

### 4.1 两种显式运行信任档位（`trust`）

| 能力维度 | `trust: 'trusted'`（默认：可信作者/本地/后台出版） | `trust: 'safe'`（不可信用户输入 / 多租户 SaaS / 公开评论渲染） |
| --- | --- | --- |
| 文档内 `#{...}` / `#(...)` / `#let` JS 脚本 | ✅ 允许执行（`AsyncFunction`） | ❌ **完全禁用**：JS 孔洞不生成/不执行；含 JS 表达式触发安全诊断 `unsafe-script` |
| 纯数据参数（`LCONST` & `#[...]` / `[...]`） | ✅ 允许 | ✅ **允许**：由 C++ 编译为无孔洞 `LowerProgram`（`holes == 0`），经 **Host `LowerProgram` VM** 线性受限解码执行并递归校验所有后代无 JS 孔洞 |
| `#template` / `#use` | ✅ 支持 `tsm:*`、本地及宿主允许的模块 | ✅ **仅允许 `tsm:*` 内置或宿主预解析的信任模板工厂/不可变受控包**（文档传参限纯数据，受信任模板可运行自身逻辑并对参数与资源做校验）；禁止任意路径/网络导入与浏览器端未授权水合回退 |
| `#raw(html)` | ⚠️ **默认关闭**；仅当宿主显式配置 `allowRawHtml: true` 或由受信任宿主处理器生成时输出原生 HTML | ❌ **永久禁用**：强行将 `raw` 退化为纯文本或安全错误占位节点 |
| 自定义 CSS 类 `class` / Token | ✅ 校验白名单（仅安全字符/绘制属性） | ✅ 严格校验（`data-` / `style` 注入全拦截） |
| 资源加载（图片/文献） | 按 `ResourcePolicy` 白名单加载 | 严格限制于允许的 HTTPS CDN 或宿主代理，默认禁止内网/本地绝对路径 |
| 静态导出与浏览器水合 | 按正常配置嵌入水合脚本 | 若浏览器端**缺少**宿主认可的安全模板注册表，水合器**MUST 保持静态语义页面**，严禁携带原文 `engine.typeset()` 静默升级为 `trusted` |

> **安全边界宣言**：Spec **明确声明**——`trust: 'trusted'` 模式下 Node/Worker 内的 JS 具备完整宿主编程能力（不声称“JS 沙箱隔离 OS/网络”）；**任何处理不可信用户的场景 MUST 启用 `trust: 'safe'`**。

### 4.2 URL 策略与 `ResourceLocator` 加固
1. **封堵 URL 策略漏洞（`url_policy.def` & `urlAllowed`）**：
   - 显式拒绝**协议相对 URL**（`//evil.com/...`）：任何以 `//` 开头且无显式白名单协议的 URL 均禁止作为 `Load`、`Image` 或 `Link`；
   - `data:` 策略从宽泛 `data:image/*` 收窄为**仅光栅图像 MIME 白名单**（`image/png`、`image/jpeg`、`image/gif`、`image/webp`、`image/avif`），**封杀 `data:image/svg+xml`**；
   - 解析相对路径后（`new URL(s, base)`）**MUST** 再次执行 `urlAllowed` 校验（堵住 `file://` base 绕过）；
2. **文件与模块加载防线（消 TOCTOU 与不可见传递导入）**：
   - 统一路径分隔符（兼容 Windows `\` 与 POSIX `/`），检查 `within(real, rootDir)` 时确保 `rootDir` 带边界斜杠；
   - **区分两种模块加载机制**：`trust: 'safe'` **严禁**对已读取并哈希校验的 URL 再调用一次未受验的 `import(url + '?h=...')`（彻底杜绝校验与二次读取间的 TOCTOU 以及动态传递依赖无法被 `module-graph.mjs` 枚举的风险），仅允许调用宿主预先装配的同步/预解析 `TemplateFactory` 或不可变哈希锁定构建产物；`trust: 'trusted'` 对 `.tsmf` 等文件直接基于 `realpath` 读取单一字节流，并让文档可控资源的 HTTP 重定向始终处于活跃 `ResourceJob` 策略监督之下；
   - 严格强制执行 **`requester` 隔离**（如 `project.labels` 仅对 `requester === 'input'` 可见，禁止普通 `$.load()` 跨区读取）；
   - Node 端启用 SSRF 防护钩子（可选/默认禁止解析私有/回环网段 IP 访问远程资源）。
