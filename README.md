# GMKERNEL para Galaxy S20 FE Exynos

Kernel Linux 4.19 para o **Samsung Galaxy S20 FE Exynos (SM-G780F / r8s)**.
Projeto mantido por [GMNevz](https://github.com/edugrepo1-jpg).

## GMKERNEL v5.0.0

- Port do Ragnarok Sweep para o r8s, com clocks automáticos e controle térmico ativo.
- CPU M5 até 3.341 MHz, Cortex-A76 até 2.504 MHz e Cortex-A55 até 2.002 MHz.
- Mali-G77 até 1.196 MHz, com ajuste de tensão e recuperação de falhas do driver.
- ChargeMaxV3 ativo para carregamento rápido via cabo.
- KernelSU-Next integrado. O build testado com ColorOS usou SuSFS 2.3.0 NON-GKI e Manager com UAPI 6.

## Créditos

- **RAGNARØK Sweep** serviu de referência para os clocks de CPU e GPU, as transições DVFS e a política térmica. O port usou o pacote `z3s` de 27/11/2026 como referência para o r8s. Na série RAGNARØK, **Vinix120Hz** é creditado pela criação do kernel e pelo sistema de build, **KØRD (`Kord990exynos`)** pelos ajustes de tensão, estabilidade e térmica, e **Shinekozi** pelos testes no r8s. [Tópico do Sweep no XDA](https://xdaforums.com/t/ragnarok-sweep-cpu-gpu-overclock-for-exynos-990samsung-galaxy-s20-s20-s20-ultra-exynos-990.4810472/) · [Créditos do RAGNARØK 2.3](https://github.com/Vinix120Hz/CyberInfintyKernel/releases/tag/2.3) · [RAGNARØK Valhalla V1](https://github.com/Vinix120Hz/CyberInfintyKernel/releases/tag/v1)
- **Android-Artisan e contribuidores do ArtisanKRNL**, incluindo **At30c**, pela árvore Exynos 990 e pelos backports de Android incorporados na base. **GMNevz** mantém a adaptação ao r8s e a integração do ChargeMaxV3. [ArtisanKRNL](https://github.com/Android-Artisan/android_kernel_samsung_exynos990) · [Contribuição de At30c](https://github.com/edugrepo1-jpg/android_kernel_samsung_exynos990/commit/9c104b43f6572df32e52e4c23499d47c33e980c5) · [Base r8s e ChargeMaxV3](https://github.com/edugrepo1-jpg/android_kernel_samsung_exynos990/commit/16df24ea7b48eb426fce2ff6b751585cc81a19a4)
- **Comunidades Linux, Android e CIP** pela base Linux 4.19 e pela manutenção da série. **Samsung** pela plataforma Exynos 990 e pelos drivers do aparelho. **Arm** pelo driver Mali. [Linux 4.19](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tag/?h=v4.19) · [Android Common Kernel](https://android.googlesource.com/kernel/common/) · [Linux CIP](https://git.kernel.org/pub/scm/linux/kernel/git/cip/linux-cip.git/) · [Samsung Open Source](https://opensource.samsung.com/) · [Driver Mali](drivers/gpu/arm/)
- **Equipe KernelSU-Next** pelo driver Legacy e pelo Manager. **tiann e os contribuidores do KernelSU** pelo projeto original. [KernelSU-Next Legacy](https://github.com/KernelSU-Next/KernelSU-Next/tree/e5f5ec998de88b9fc43c62cff8f7ae12d3f4800a) · [Manager testado](https://github.com/KernelSU-Next/KernelSU-Next/actions/runs/46346638098) · [KernelSU](https://github.com/tiann/KernelSU)
- **simonpunk e os contribuidores do SuSFS** pelo projeto original. **fabiannabil1** pelo backport 2.3.0 para Linux 4.19 NON-GKI usado como referência para o port ao r8s. [SuSFS upstream](https://gitlab.com/simonpunk/susfs4ksu) · [Backport 4.19 e seus créditos](https://github.com/fabiannabil1/susfs-4.19-nongki#credits)
- **OPPO e os mantenedores do port ColorOS para r8s** pela ROM usada nos testes. **topjohnwu** pelo MagiskBoot usado para empacotar o `boot.img` e **TeamWin** pelo TWRP. [Magisk](https://github.com/topjohnwu/Magisk) · [TWRP](https://twrp.me/)

## Código e build

A tag [v5.0.0-source](https://github.com/edugrepo1-jpg/GMKERNEL/tree/v5.0.0-source)
preserva a árvore da [revisão original do kernel](https://github.com/edugrepo1-jpg/android_kernel_samsung_exynos990/tree/973e0b2d0ca17318087fd0e2eec71eccf7d9526d).
O submódulo KernelSU-Next aponta para a revisão usada nesse build.

Os três arquivos do SuSFS 2.3.0 usados no r8s e o patch exato do KernelSU-Next
estão públicos com as licenças originais. [Fontes dos componentes](https://github.com/edugrepo1-jpg/GMKERNEL/tree/components-v5.0.0)

A reprodução do ZIP testado também exige a integração do SuSFS aos arquivos
do kernel e o cabeçalho e ramdisk da versão de ColorOS usada no r8s.
A imagem combinada envolve o kernel GPLv2-only e o SuSFS GPLv3. [Execução original do GitHub Actions](https://github.com/edugrepo1-jpg/gm-r8s-susfs-ci/actions/runs/46712202650) · [Compatibilidade das licenças GNU](https://www.gnu.org/licenses/gpl-faq.html#AllCompatibility)

A licença do kernel está em [COPYING](COPYING). A documentação está em
[Documentation](Documentation/).
