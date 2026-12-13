# Reedbench 正式站

站点位于 `https://reedbench.20264096.xyz/`。VPS 的工作目录是 `/home/Reedbench`。Caddy 只读取 `site/current`，证书和运行状态分别保存在 `data`、`config`。不要把这两个目录提交到 Git 或放进站点目录。

## 构建和上传

在官网仓库检查构建计数和暂存区，按项目规则完成本次维护构建。下面的 PowerShell 命令在独立进程中设置正式站环境变量。若当前版本已用相同参数构建并通过检查，可直接打包。

```powershell
pwsh -Command '$env:SITE_URL="https://reedbench.20264096.xyz/"; $env:INDEX_SITE="true"; ./scripts/Build.ps1 -Message "Verify the production website for VPS deployment"'
$release = git rev-parse --short HEAD
$archive = Join-Path $env:TEMP "reedbench-$release.tar.gz"
tar -czf $archive --exclude=_headers -C dist .
Get-FileHash -Algorithm SHA256 -LiteralPath $archive
```

通过 SSH 将压缩包上传到 VPS 工作目录。首次部署时再上传 `compose.yaml` 和 `conf/Caddyfile`，保持相对路径。仅在首次初始化时执行以下命令。运行容器的 UID 和 GID 与 Compose 配置一致。

```sh
cd /home/Reedbench
install -d -m 0755 site/releases
install -d -m 0700 -o 10001 -g 10001 data config
docker compose config -q
docker compose run --rm --no-deps web caddy validate --config /etc/caddy/Caddyfile
```

## 切换版本

在 VPS 工作目录下执行，传入本次提交短哈希和本地 SHA-256。版本目录必须是新的。保留上一个版本，以便回滚。

```sh
publish_site() (
  set -eu
  release="site/releases/$1"
  archive="reedbench-$1.tar.gz"
  printf '%s  %s\n' "$2" "$archive" | sha256sum -c -
  mkdir "$release"
  tar -xzf "$archive" --no-same-owner -C "$release"
  test -s "$release/index.html" && test -s "$release/zh/index.html" || exit 1
  readlink site/current || true
  ln -s "releases/$1" "site/.next-$1"
  mv -Tf "site/.next-$1" site/current
)
# publish_site <提交短哈希> <SHA-256>
```

首次上线时，Cloudflare 中只新增 `reedbench` 的 A 记录，指向 VPS 并开启代理。保持完全（严格）加密，确保端口 80 的 `/.well-known/acme-challenge/` 请求可到达 Caddy，供 Let's Encrypt 签发和续期使用。启动 `docker compose up -d`，检查 `docker compose ps` 和 `docker compose logs --tail 30 web`。

仅更新静态文件时，切换链接后即可生效。在本地官网仓库运行 `node scripts/check-vps.mjs`，验证 HTTPS 跳转、Cloudflare 响应、线上文件与本地正式版的一致性及视频分段请求。该检查独立于构建。若仅个别文件不一致，先检查 CDN 是否缓存了旧版。

如需回滚，在工作目录用 `ln -s releases/旧版本号 site/.rollback` 和 `mv -Tf site/.rollback site/current` 恢复原链接。首次部署没有旧版本时，撤回新增的子域名记录并在此目录执行 `docker compose down`，保留证书目录。
