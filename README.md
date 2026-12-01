# Componentes do GMKERNEL v5.0.0

- `fs/susfs.c`, `include/linux/susfs.h` e `include/linux/susfs_def.h` são os arquivos do SuSFS **v2.3.0 NON-GKI** usados no r8s. O projeto original é [susfs4ksu, de simonpunk](https://gitlab.com/simonpunk/susfs4ksu). O port para Linux 4.19 usou como referência [susfs-4.19-nongki, de fabiannabil1](https://github.com/fabiannabil1/susfs-4.19-nongki). A licença está em [LICENSE](LICENSE).
- [kernelsu-next-r8s.patch](kernelsu-next-r8s.patch) contém as alterações aplicadas sobre o [KernelSU-Next Legacy `e5f5ec998de8`](https://github.com/KernelSU-Next/KernelSU-Next/tree/e5f5ec998de88b9fc43c62cff8f7ae12d3f4800a) na build do r8s. A licença do projeto está em [LICENSE-KERNELSU-NEXT](LICENSE-KERNELSU-NEXT).

O [código-base do GMKERNEL](https://github.com/edugrepo1-jpg/GMKERNEL/tree/v5.0.0-source) usa GPLv2-only. Esta publicação contém os componentes GPLv3. A reprodução do ZIP também requer a integração de SuSFS no kernel e o ramdisk da versão de ColorOS usada no aparelho.
