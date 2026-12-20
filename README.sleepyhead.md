# Sleepyhead · Exynos 990 kernel 7

Esta branch começa na revisão `1999b8dfb7baf1c0550b85204c51dcd59af83863` do [pulpoff/linux-r8s](https://github.com/pulpoff/linux-r8s/tree/1999b8dfb7baf1c0550b85204c51dcd59af83863). O Linux 7.2.15 é a referência inicial de hardware. A série 7.2 encerrou manutenção, então a versão de distribuição precisa de uma série 7.x mantida e de nova qualificação.

A compilação do GitHub usa `exynos9830_defconfig` para as opções comuns e aplica `r8s.config` para o Galaxy S20 FE. O CI confere que BinderFS, EROFS, F2FS e o controlador UFS continuam embutidos após a resolução do Kconfig. A lista de DTBs vem de `scripts/sleepyhead/exynos990-devices.json`, que associa cada placa ao modelo comercial. A imagem de compilação usa initramfs interno vazio. Image, DTBs, configuração e checksums servem para inspeção da build.

O Studio e o catálogo OTA agrupam os aparelhos em seis famílias. O manifesto
do kernel lista também a placa de cada modelo comercial dentro da família.
A contagem de DTBs depende das variantes de hardware. A família x1s, por
exemplo, usa DTBs distintos para 4G e 5G, com mapas de RAM diferentes.

| Família | Modelos | Estado dos DTBs |
| --- | --- | --- |
| r8s · Galaxy S20 FE | SM-G780F | Presente. Primeiro alvo de boot Android. |
| x1s · Galaxy S20 | SM-G980F e SM-G981B | Presentes para 4G e 5G. |
| y2s · Galaxy S20+ | SM-G985F e SM-G986B | Descrições iniciais de placa e UFS. |
| z3s · Galaxy S20 Ultra | SM-G988B | Placa compartilhada do S20/S20+ (One UI, `exynos990-hubble-lte-common.dtsi`) com os valores do z3s (painel hubble3, toque, bateria, câmeras). Usa só 8 GB de RAM até conferir o mapa do aparelho. Não testado em hardware. |
| c1s · Galaxy Note20 | SM-N980F e SM-N981B | DT do SM-N981B existente. Descrição inicial para SM-N980F. |
| c2s · Galaxy Note20 Ultra | SM-N985F e SM-N986B | Descrições iniciais com UFS e geometria de framebuffer do [port experimental do SM-N986B](https://github.com/omnipha/linux-samsung-s20-note20-exynos990/blob/bf0ac55b1284cdd12771e2e18fa101f79615c8da/arch/arm64/boot/dts/exynos/exynos990-c2s.dts). |

Os seis DTs novos dependem de um carregador que passe a RAM utilizável
e preserve as reservas de firmware do aparelho real. O framebuffer de
transição fica desativado até conferir o scanout entregue pelo bootloader.
Tela nativa, toque, rádio e demais periféricos dessas variantes precisam
de integração própria. O ZIP de distribuição deve aguardar a validação
do boot em cada modelo.

Os DTs compartilham a descrição do Exynos 990 em `arch/arm64/boot/dts/exynos/exynos990.dtsi`. Cada placa tem seu próprio modelo e suas ligações de painel, toque, alimentação e rádio. O r8q usa Snapdragon SM8250 e fica fora dos alvos.

A qualificação da ROM começa pelo boot do Android com ramdisk, UFS, ADB e SELinux enforcing. Depois compara tela a 120 Hz, GPU, Wi-Fi, SIM, dados móveis, chamadas e IMS, GPS, sensores, áudio, câmeras, Bluetooth, NFC, biometria, USB, carga e suspensão. O 4.19 em uso no r8s é a referência funcional para essa comparação.

O DTB r8s habilita os dois nós UFS que a imagem de produção do VibeOS já ligava. No ColorOS de referência, raiz, vendor, product e odm são EROFS, /data é F2FS e /metadata é ext4. O próximo passo de boot requer empacotar o ramdisk Sleepyhead e validar o mapa de partições. A configuração de criptografia de disco e o acesso a /data ainda precisam de validação com o Android da ROM.

## Compatibilidade de userspace Android

O perfil Sleepyhead ativa os eventos USB do Android e o shim de ioctls de
ashmem para memfd. O shim é ligado a `shmem`, sem depender do driver
`ASHMEM_C`. O port ainda precisa confirmar que o init da ROM seleciona
memfd antes de iniciar os serviços que consomem memória compartilhada.
A compilação desses patches sozinha não comprova a inicialização.

O script `build.sh -m x1slte` compila o `Image`, o DTB e os fontes DTBO
do modelo em `arch/arm64/boot/dts/samsung` dentro de `out/`. Os arquivos `Image`,
DTB, `dtb.img`, `dtbo.img`, `boot.img` e o ZIP ficam em `build/out/<codinome>/`.
O `boot.img` Android v2 usa os utilitários e assets versionados em `toolchain/` e `build/`.
O fluxo ainda usa o boot direto do `Image`; a integração posterior do shim/FIT
permanece separada.

## ZIP unificado de recuperação

`build.sh` gera um ZIP por modelo em `build/out/<codinome>/`. O helper
`scripts/sleepyhead/build-kernel-zip.py` também aceita `--model` para empacotar
um par `boot.img` + `dtbo.img` específico; sem essa opção continua aceitando
um catálogo completo em `PARES/<codinome>/`. O script falha se algum par estiver ausente,
se o cabeçalho Samsung indicar outra placa ou se o DTBO indicar outro aparelho.

O instalador identifica o aparelho pelo bootloader, confere o modelo Samsung
informado pelo recovery quando disponível, extrai apenas o par correspondente
e verifica os hashes e tamanhos antes de escrever. Durante a instalação
mantém as duas partições anteriores no armazenamento temporário do recovery,
confere o que gravou e tenta restaurar ambas se alguma escrita falhar.
O instalador só abre os blocos `boot` e `dtbo`.

Antes de distribuir, cada par precisa inicializar a ROM Sleepyhead no modelo
correspondente e passar pela qualificação de periféricos. O artefato
`exynos990-kernel7-compile-only` contém o Image e os DTBs de compilação gerados em `out/`.

## Dependências dos HALs Android

A configuração Sleepyhead inclui o DMA-BUF system heap e uma interface ION
limitada a buffers de sistema em cache. A adaptação segue a descoberta do
[port do Miguel](https://github.com/miguelbarretoo/yet_another_990_upstream/commit/40a07b57ffbf).
Alocações seguras, sem cache e heaps privados dos HALs ainda precisam de
integração própria. O controlador gráfico do kernel 7 continua Panfrost e
precisa de uma pilha gráfica Android compatível.

O painel EA8079 do r8s registra `/sys/class/backlight/panel`, como o driver
que acompanha o ColorOS atual. A curva de 0 a 255 permanece a do painel DRM.
O ajuste com fator 100 do S6E3HAB da One UI resolve outra escala.

O artefato `r8s-kernel7-android-modules` carrega os novos módulos
descomprimidos, a ordem de carga, as dependências, a revisão e os hashes.
A montagem segue o layout plano usado por Android e pelo empacotador 5.15
do Miguel. Wi-Fi, modem e sensor hub precisam de firmware e adaptação de
HAL. A build conserva a lista separada do ramdisk de primeiro estágio.

## Diagnóstico do ABOX no x1slte

A build de diagnóstico b105 concluiu o boot da ArtisanROM com o ABOX pai
ativo. Ela pulou a criação dos dispositivos VDMA e dos filhos do Device
Tree, manteve a placa Picasso-Prince desativada e pulou o ciclo inicial de
runtime PM do ABOX.

A b106 restaurou `abox_vdma_init()` nas condições da b105 e reproduziu
o bootloop. O pstore registrou um hard lockup na CPU 3 e um panic por
volta dos 26 segundos, sem backtrace da CPU travada.

A b107 manteve os handlers de IPC de playback e captura e pulou o
registro dos 32 dispositivos de plataforma VDMA. O Android chegou a
`sys.boot_completed=1` e manteve o mesmo processo `system_server` após
70 segundos de uptime. O teste limita a investigação à criação dos
dispositivos VDMA e ao probe que ela dispara. A reprodução de áudio
ficou fora do teste.
