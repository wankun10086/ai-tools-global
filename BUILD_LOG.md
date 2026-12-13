# Reedbench 构建记录

每次维护构建通过后记录一条，第二个节点触发推送。用 `git log --oneline -- BUILD_LOG.md` 查看对应提交，用 `pwsh -File scripts/Build.ps1 -Status` 查看待同步次数。

## 时间 | 分支 | 组内序号 | 变更或验证目的
- 2026-12-12T21:54:39+08:00 | main | 1/2 | Record reviewed website builds locally and sync every two successes
- 2026-12-12T21:58:09+08:00 | main | 2/2 | Test checkpoint recovery and verify the GitHub Pages build
- 2026-12-12T22:24:55+08:00 | main | 1/2 | Introduce the bilingual Reedbench positioning and support isolated web apps and templates
- 2026-12-12T22:53:54+08:00 | main | 1/2 | Introduce PageRiff beta with five selectable homepage studies in English and Chinese
- 2026-12-12T22:58:31+08:00 | main | 2/2 | Explain design tradeoffs and preserve selected studies across the Pages preview
- 2026-12-13T13:57:15+08:00 | main | 1/2 | Configure and verify Reedbench production hosting with Caddy on the VPS
- 2026-12-13T14:04:32+08:00 | main | 2/2 | Preserve production HTML through Cloudflare and verify deployed files and media
- 2026-12-13T14:21:07+08:00 | main | 1/2 | Deploy verified main pairs with a restricted VPS receiver, rollback and independent retries
- 2026-12-13T14:23:42+08:00 | main | 2/2 | Verify production media types, cache revalidation and reproducible public assets on automatic release
- 2026-12-13T14:42:41+08:00 | main | 1/2 | Add French, German and Traditional Chinese across Reedbench and retain three confirmed VPS releases
- 2026-12-13T14:48:22+08:00 | main | 2/2 | Verify all five live homepages, align subtitle downloads and fix narrow-screen sample overflow
- 2026-12-13T15:10:52+08:00 | main | 1/2 | Add multilingual administrator and user sign-in with private server sessions and admin-only provisioning
- 2026-12-13T15:14:44+08:00 | main | 2/2 | Verify account entry points and uncached live sessions on release and document administrator setup
- 2026-12-13T15:38:26+08:00 | main | 1/2 | Allow regular signup and protect paid project guides and media with individual administrator approvals
- 2026-12-13T15:46:41+08:00 | main | 2/2 | Verify protected content on release and clarify checkout, access status and preview behavior
