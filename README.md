# Reedbench · AI 工具出海

Small tools for the repetitive work nobody enjoys. 解决那些不得不做、却总在重复的工作。

独立工具官网。根路径默认显示英文，页首的语言菜单可切换法语、德语、简体中文和繁体中文。切换时保留当前页、查询参数和锚点。官网使用 Astro、TypeScript 和内容集合，编译输出到 `dist/`。公开站点不需要模型密钥。

## 仓库分工

按[分仓规则](AGENTS.md)，本仓库维护官网、产品介绍、网页演示素材和站点发布脚本。每款工具都在独立的本地目录和 GitHub 仓库中维护源码、测试、开发文档和打包脚本。构建官网无需克隆工具仓库。

- [TernCue](https://github.com/wankun10086/terncue) 的源码、MIT 许可证和下载包在公开仓库中提供。
- DemoFrame 在独立的私有仓库维护。内测期间，官网仅展示多语言介绍和演示素材。
- PageRiff 独立维护和部署。官网公开项目名称和简介，付费资料包括五份首页设计样稿和布局选择练习。开通官网资料不包含产品内测邀请、安装包或工具授权。

## 本地开发

使用 `.node-version` 中的 Node 版本和 npm。

```sh
git clone https://github.com/wankun10086/ai-tools-global.git
cd ai-tools-global
npm ci
npm run dev
```

访问 [本地首页](http://127.0.0.1:4321/)。执行 `npm test` 校验样例和内容，`npm run check` 检查类型。执行 `npm run build` 生成静态站并检查每一页的内部链接、语言、下载入口与搜索元数据。普通本地构建和 CI 不修改 Git。

维护更新先查看 [Bug 日志](BUG_LOG.md)，按[项目规则](AGENTS.md)审核并暂存相关文件，再使用 PowerShell 7 运行 `pwsh -File scripts/Build.ps1 -Message "本次更新说明"`。脚本执行完整构建，每次成功将[构建记录](BUILD_LOG.md)与更新一起提交到本地，每两次成功推送并核对一次。使用 `-Status` 查询进度，`-RetryPush` 重试同步。失败时补全日志中的原因、修复和回归检查。

## 登录和账号管理

所有项目都在首页可见。TernCue 和 DemoFrame 的介绍与演示免费开放。访客可在[中文登录窗口](https://reedbench.20264096.xyz/zh/#account)选择「注册账号」，自行注册只会获得普通用户权限。五种语言共用同一账号，无需邮箱。

- 管理员在「我的账号」中创建普通用户，设置临时密码，也可以停用或重新启用账号。停用会撤销该用户的全部会话。重新启用后需要重新登录。
- 管理员创建的普通用户首次登录须更换临时密码。自行注册后直接登录。用户名为 3 至 32 个英文字母、数字、点、下划线或短横线，以字母或数字开头，不区分大小写。密码长度为 15 至 128 个字符。
- 登录会话最长 12 小时。退出会终止当前会话。修改密码后仅保留当前设备的新会话。

使用 `npm run dev` 进行本地联调。首次测试时，在本机终端运行 `node server/admin.mjs admin`，输入并确认独立的开发密码。开发数据库位于用户主目录的 `.reedbench-dev/`。本地接口仅接受来自 `127.0.0.1` 的请求。GitHub Pages 等纯静态预览隐藏登录入口。正式站的服务安装和数据目录见[部署说明](deploy/vps/README.md)。

## 申请、收款和授权

1. 用户在 [PageRiff 详情页](https://reedbench.20264096.xyz/zh/tools/pageriff/)申请解锁。提交申请免费，可填写最多 120 个字符的订单参考号，也可在待审核期间补填或更新。切勿填写银行卡号、密码或其他敏感信息。
2. 管理员在「我的账号 → 收款设置」按项目填写含币种的价格、收款说明和可选的第三方收款链接。全部留空时可先受理申请，另行约定付款。使用链接时应填写价格并核对实际收款页面。仅接受 `https://buy.stripe.com/<id>` 或 `https://www.paypal.com/ncp/payment/<id>`，不带查询参数。设置对登录用户可见，五种语言共用同一份设置。
3. 管理员在收款平台核实到账情况，在「我的账号 → 项目授权审核」搜索用户名或项目，批准、拒绝或撤销单个用户的项目权限。参考号只作核对线索。本站不接收支付回调，付款后仍需管理员批准。
4. 用户通过「我的账号 → 我的项目」或项目详情页刷新审核状态。批准后可查看正文及样稿，拒绝或撤销后可重新申请。服务端对每次正文和图片请求检查权限。曾经公开的文件可能仍在历史提交或他人的下载中。

## 上架与更新

1. 公开产品先在产品公开仓库发布版本。桌面工具把安装包放到 GitHub Releases，使用固定文件名。需要验证 TernCue 下载时执行 `node scripts/check-release.mjs`，它会匿名读取 ZIP 并核对 SHA-256。
2. 在 `src/content/tools/` 复制一份 JSON，以英文小写短横线命名。填写版本、日期和公开仓库，用 `en`、`fr`、`de`、`zh`、`zh-hant` 五个字段分别填写用途、费用和安装说明，配图放在 `public/media/`。类型支持 desktop、extension、skill、mcp、template 和 web。没有安装包时省略 asset，项目 README 需要有 installation 锚点。
3. 免费项目使用 `"tier": "free"`，默认用产品配图，定制交互预览见 `ToolShowcase.astro`。版本更新时把最新记录放到 changes 第一项，同步修改 version。每条更新也要填写五种语言。
4. 付费项目参考 `pageriff.json`，使用 `"tier": "paid"`，只提交名称、状态、发布日期和五语简介。资料按[部署说明](deploy/vps/README.md)单独安装，严禁放入公开仓库、构建目录、演示素材或静态预览。纯静态预览将申请者引导到正式站。

各语言的路径和 HTML 语言标签见 `src/lib/locales.ts`，界面文案和文章分别在 `src/lib/ui.ts`、`src/lib/articles.ts`。TernCue 的首页演示、详情和教程从相应的双语 SRT 样例读取同一条字幕。英文站保留原有英简示例，其余页面展示英文原句与当前语言的译文。

数字模板用 `template`，可通过 `asset` 指向独立仓库 Release 的公开文件。网页工具用 `web`，省略 `asset`，可用 `webUrl` 链接独立部署的公开 HTTPS 应用，保留安装说明。两个类型均可仅链接公开仓库的安装说明。收费交付由独立渠道管理，目录和网页工具入口均不放结账地址、授权信息或私有文件。

邀请内测的工具可参考 `demoframe.json`，设置 `"status": "private-beta"`，省略 `github`、`asset` 和 `webUrl`。页面和结构化数据会隐藏下载入口。DemoFrame 的详情路径为各语言前缀下的 `tools/demoframe/`。网站仅使用模拟数据样片的网页压缩版和界面图。原始样片、草稿和内测安装包留在本地。公开发布后将状态改为 `public`，补充公开仓库和版本文件名，并更新五种语言的内测说明。

## 部署

**VPS 正式站**

[English](https://reedbench.20264096.xyz/) · [Français](https://reedbench.20264096.xyz/fr/) · [Deutsch](https://reedbench.20264096.xyz/de/) · [简体中文](https://reedbench.20264096.xyz/zh/) · [繁體中文](https://reedbench.20264096.xyz/zh-hant/)

在已配置发布密钥的电脑使用 `scripts/Build.ps1`，每组第 2 次成功构建核对 GitHub 的 `main` 提交后自动发布，验收五语页面和全部公开文件后，VPS 仅保留最近三个成功发布的版本（含当前版本）。其他分支只同步 GitHub。发布失败运行 `pwsh -File scripts/Build.ps1 -RetryDeploy`，无需再次推送。配置、验收和回滚见 [VPS 部署说明](deploy/vps/README.md)。

**Cloudflare Pages 备选部署** 可导入官网仓库 `ai-tools-global`，选择 main、构建命令 `npm run build`、输出目录 `dist`，Node 版本按 `.node-version`。不填 SITE_URL 时使用 Cloudflare 提供的 CF_PAGES_URL。所有预览页默认 noindex，但持链接者仍可访问。不要在 public 目录放入内部材料。

绑定自有域名后再在生产环境设置 `SITE_URL=https://实际域名/` 和 `INDEX_SITE=true`，核验 canonical、语言对应地址及 sitemap-index.xml，再启用 Cloudflare Web Analytics 和 Search Console。部署前更新隐私披露。预览环境继续禁用索引。

**GitHub Pages 预览** 使用官网仓库自己的 `gh-pages` 分支。[中文首页](https://wankun10086.github.io/ai-tools-global/zh/) · [英文首页](https://wankun10086.github.io/ai-tools-global/)。预览站禁止收款或部署后台。

在 PowerShell 中设置 `$env:SITE_URL='https://wankun10086.github.io/ai-tools-global/'`，保持 `INDEX_SITE` 未设置。通过上述维护流程构建，等本组第二次成功并确认 `main` 已同步后，再执行 `node scripts/publish-preview.mjs`。脚本只向 `wankun10086/ai-tools-global` 发布静态预览。切回本地开发前执行 `Remove-Item Env:SITE_URL`。

## 资料

- [首发执行手册](docs/launch/README.md) · [英文访谈与渠道素材](docs/launch/fieldwork.md) · [指标模板](docs/launch/metrics.csv)
- [设计复核](design-qa.md) · [41 秒演示](public/media/TernCue-demo.mp4)
- 字体为 Libre Caslon Display 和 Source Sans 3，使用 Fontsource 自托管。图标来自 Phosphor 与 Simple Icons。火车场景及芦苇标志为本项目生成素材，软件界面来自 TernCue。
