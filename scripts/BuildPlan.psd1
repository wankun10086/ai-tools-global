@{
    Origin = 'https://github.com/wankun10086/ai-tools-global.git'
    Deploy = @{ Branch = 'main'; Program = 'node'; Arguments = @('scripts/deploy-vps.mjs') }
    Steps = @(
        @{ Name = 'Website build and link checks'; Program = 'npm'; Arguments = @('run','build') }
    )
}
