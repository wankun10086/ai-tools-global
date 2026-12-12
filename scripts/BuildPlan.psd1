@{
    Origin = 'https://github.com/wankun10086/ai-tools-global.git'
    Steps = @(
        @{ Name = 'Website build and link checks'; Program = 'npm'; Arguments = @('run','build') }
    )
}
