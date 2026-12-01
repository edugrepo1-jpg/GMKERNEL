# GMKERNEL para Galaxy S20 FE Exynos

Kernel Linux 4.19 para o **Samsung Galaxy S20 FE Exynos (SM-G780F / r8s)**.
Projeto mantido por [GMNevz](https://github.com/edugrepo1-jpg).

## GMKERNEL v5.0.0

- Port do Ragnarok Sweep para o r8s, com clocks automáticos e controle térmico ativo.
- CPU M5 até 3.341 MHz, Cortex-A76 até 2.504 MHz e Cortex-A55 até 2.002 MHz.
- Mali-G77 até 1.196 MHz, com ajuste de tensão e recuperação de falhas do driver.
- ChargeMaxV3 ativo para carregamento rápido via cabo.
- KernelSU-Next integrado. O build testado com ColorOS usou SuSFS 2.3.0 NON-GKI e Manager com UAPI 6.

## Código e build

A tag [v5.0.0-source](https://github.com/edugrepo1-jpg/GMKERNEL/tree/v5.0.0-source)
preserva a árvore da [revisão original do kernel](https://github.com/edugrepo1-jpg/android_kernel_samsung_exynos990/tree/973e0b2d0ca17318087fd0e2eec71eccf7d9526d).
O submódulo KernelSU-Next aponta para a revisão usada nesse build.

O [build de teste no GitHub Actions](https://github.com/edugrepo1-jpg/gm-r8s-susfs-ci/actions/runs/46712202650)
aplica os patches do SuSFS, guardados em um artefato criptografado.
A imagem testada foi empacotada com o cabeçalho e o ramdisk do ColorOS do r8s.

A licença do kernel está em [COPYING](COPYING). A documentação está em
[Documentation](Documentation/).
