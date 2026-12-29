# Continuar o trabalho no XeGfx Enhanced

**Ponto de parada em 29 de dezembro de 2026.** A branch [engineering/46a3-display-sync-pm](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/tree/engineering/46a3-display-sync-pm) parte de `7007e77e1b77525f27dc9ed2ff7504258c29f6a0`. É uma versão de desenvolvimento, sem instalação de kexts, atualização de EFI ou validação de boot. Para conferir a revisão exata, use `git log -1 --format=%H` no checkout da branch.

## Como retomar

1. Consultar `CONTRIBUTING.md`, `CHANGELOG.md` e `git status -sb`. Preservar alterações locais. Comparar o histórico com a base usando `git log --oneline 7007e77..HEAD`.
2. Conferir o dispositivo físico, a versão do macOS e `sysctl debug.xegfx_stage`. Os programas de GPU abaixo usam o kernel e o Mesa presentes na máquina. Os testes VFE exigem a 46A3 e o estágio 7. Executar como usuário comum.
3. Repetir primeiro os testes que envolvem a área escolhida. Manter os logs privados e usar diretórios novos por rodada. O primeiro objetivo sugerido é reunir os testes existentes no executor do pilar 7. Em seguida, tratar uma mudança de sincronização do pilar 1 por vez.
4. Reservar qualquer instalação, alteração de EFI ou ciclo real de suspensão para uma etapa separada com autorização, cópia verificada e recuperação definida. O histórico de uma versão instalada não qualifica uma kext recém-compilada.

## O que já está na branch

| Área | Código e comportamento |
| --- | --- |
| Painel | `kexts/XeGfxIntelFB/{aci_visual.h,xifb_visual.h,xifb_vbt.h,intelfb.cpp}` recupera a política ACI-R1 para 46A3 e CMN15F5 de 6 bpc. O recurso exige ativação explícita por `-xegfx-adlp-visual` ou `xegfxaci=1`. A política verifica EDID, informações disponíveis da VBT e o link. Preserva os demais bits e evita aplicar o perfil a painéis de 8 ou 10 bpc. |
| IOSurface | `plugin/NVMTLObjects.m` e `plugin/nvmtl_vk.c` renovam as ligações de vistas graváveis no compute e tratam cópias destacadas. O recorte usa a identidade PCI de `aci/aci_target.h`. `XEGFX_ACI_VFE=0` é um controle de teste por processo. |
| Metal 4 | `plugin/NVMTLMetal4.m` e `plugin/fluid_feedback.h` tratam o despacho de feedback do Tahoe. Um lote publica uma conclusão depois de todos os membros, inclusive no caso de erro. |
| Arquivos de pipeline | `plugin/NVMTLBinaryArchive.m` e `plugin/xe_pipeline_cache.h` gravam e validam módulos SPIR-V de compute, vértice e fragmento e os dados de `VkPipelineCache`. O consumidor verifica os estágios já traduzidos. Ainda há tradução de AIR. |
| Tradutor | `translator/translator/src/reflect/heap.rs`, `translator/wrapper/src/lib.rs` e `plugin/NVMTLLibraryLoad.m` negociam o conjunto de descritores 2, refletem vistas tipadas e separam as chaves do cache. A resolução de símbolos precede a alocação de descritores para evitar entrada recursiva em `dispatch_once`. `build/check_xlate.sh` confere assinatura e ABI. |
| Vídeo | `video/vt/` e `video/src/xehost.c` validam planos, strides, vida útil e tamanho da importação. `XEVIDEO_DIRECT=1` solicita que a GPU copie para uma IOSurface importada. Havendo incompatibilidade, o caminho intermediário continua disponível. O teste confere a biblioteca da instância de VideoToolbox, além do registro. |

## Repetir a validação

São necessários os headers Vulkan, SDKs instalados para as respectivas compilações, Rust e as ferramentas SPIR-V completas. Os testes de vídeo usam FFmpeg com libaom, libvpx e x265. Configure `XEGFX_DEPS`, `XEGFX_PLUGIN_SDK` e `SDKROOT` conforme os scripts de cada componente. Mantenha as saídas em uma pasta de laboratório externa à árvore Git. Os comandos abaixo usam Bash.

```bash
set -euo pipefail
LAB=$(mktemp -d)
export XEGFX_OUT="$LAB/build"
export XEVIDEO_VK_INC="$XEGFX_DEPS/Vulkan-Headers/include"
export XEVIDEO_OUT="$LAB/video"
bash tools/tests/test_xifb_sim.sh
for t in tools/test_xifb_visual.cpp aci/tests/visual.cpp tools/tests/host/panel_depth.cpp; do
  xcrun clang++ -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=all "$t" -o "$LAB/visual"
  "$LAB/visual"
done
python3 -IB aci/tests/colour_writer.py
python3 -IB aci/tests/feedback_queue.py --san address,undefined
python3 -IB aci/tests/feedback_queue.py --san thread
bash tools/tests/host/video/run.sh
xcrun clang -std=gnu11 -Wall -Wextra -Werror -I. tools/tests/host/shader_modes.c -o "$LAB/modes"
"$LAB/modes"
(cd translator/translator/validation/fixtures/public && shasum -a 256 -c UPSTREAM.sha256)
export CARGO_TARGET_DIR="$LAB/cargo" CARGO_BUILD_JOBS=3 CARGO_PROFILE_TEST_DEBUG=0 RUST_TEST_THREADS=3
cargo test --locked --manifest-path translator/translator/Cargo.toml --no-fail-fast
cargo test --locked --manifest-path translator/wrapper/Cargo.toml --no-fail-fast
```

Para testar imagens locais sem instalar nada, usar a mesma sessão de shell. Cada execução cria uma pasta nova. A comparação com uma biblioteca de referência em `build/build_xlate.sh` é opcional via `NVGFX_REF_PKGROOT`.

```bash
RELEASE=1 bash build/build_plugin.sh
bash build/build_xlate.sh
P="$XEGFX_OUT/plugin/NVMTLDriver"
T="$XEGFX_OUT/xlate/libnvmtl_translate.dylib"
python3 -IB tools/tests/gpu/archive.py --provider "$P" --translator "$T" --output "$LAB/archive"
/usr/bin/python3 -IB aci/tests/vfe/run.py "$P" "$LAB/vfe" --translator "$T" --glass
/usr/bin/python3 -IB aci/tests/vfe/run.py audit "$LAB/vfe"
xcrun clang -std=gnu11 -I"$XEVIDEO_VK_INC" tools/tests/gpu/vk_features.c -o "$LAB/vk_features"
"$LAB/vk_features"
bash video/build.sh
for f in libnmxvt.dylib xevtencdylib xevtmovdylib xevtvp9dylib; do
  codesign -fs - "$XEVIDEO_OUT/$f"
done
python3 -IB tools/tests/gpu/video.py --bin "$XEVIDEO_OUT" --output "$LAB/media" --long-hdr
```

O teste de vídeo usa material sintético. `--long-hdr` repete 90 quadros 100 vezes e requer cerca de 1 GB temporário. Os ensaios verificam separadamente igualdade de pixels e transporte sem leitura de pixels pelo cliente. O teste de arquivo usa processos independentes, rejeita arquivos inválidos e consulta o feedback Vulkan. O teste VFE compara 17 cenários contra referências, inclusive composições com CARenderer. Um resultado limpo não atesta o WindowServer em execução.

## Pendências por pilar

| Pilar | Próximo passo verificável |
| --- | --- |
| 1. Memória e sincronização | Rastrear em `XeGfxAccel`, `userland/` e `xkpi/` o layout efetivo da IOSurface, o modificador e o domínio de cache. Exigir evidência do resolve CCS onde for necessário. Correlacionar `dma_fence`, `drm_syncobj` e `MTLSharedEvent` com conclusão por evento. Testar leituras antes e depois, incluindo timeout e perda do dispositivo. |
| 2. Display | Integrar a política por conector em `XeGfxAGDC`. Medir VBlank, HiDPI, Night Shift e reconexão. Verificar EDID CTA completo, HDMI VSDB, LPCM e ELD antes de habilitar áudio. Confirmar 4K60 e áudio com monitor conectado. Validar PSR e FBC separadamente. |
| 3. Energia | Medir RC6, SLPC, HuC, DMC e DC5/DC6 em repouso. Em `xkpi/src/i915/xg_i915_pm.c`, verificar entrada concorrente durante a drenagem, timeouts, recuperação de PPGTT e retorno do firmware. Medir potência e validar ciclos reais de sono, DarkWake e wake. A meta de 3 W continua aberta. |
| 4. Metal | Cobrir atomics, operações SIMD, argument buffers, tesselação e constantes em shaders reais. Verificar primeiro as capacidades do ANV. Avaliar ICB por compute e as limitações de mesh e object. Medir a recompilação na reabertura. Qualificar `MTLHeap`, `MTLResidencySet`, sparse, linha do tempo e a disponibilidade efetiva de VM_BIND. Executar Safari, Chromium, Electron, editores e jogos com prova da imagem carregada. |
| 5. XNU | Em `shim/src/fbsd/xg_vm.c` e `xkpi/` conferir a ponte entre pressão de memória e o shrinker do i915. Verificar bytes wired recuperados, ordem de locks, `dma_fence`, `ww_mutex`, RCU e filas. Começar com cargas limitadas e regressões de host. |
| 6. Mídia | Comparar os comandos de VDBOX e VDEnc com o iHD da geração correspondente. Validar alteração de resolução, streams variados com reordenação, pressão de memória e entrega a players e compositor. Uma cópia GPU para IOSurface não atesta ausência de todas as cópias até o scan-out. |
| 7. Portabilidade | Portar `tools/test.py` e `AGENTS.md` do projeto irmão. Registrar resultados, omissões justificadas, tempo limite e hashes. Separar os ajustes de placa restantes e montar a matriz 46A8, 46A6, A78B, A7A0, A7A1 e 9A49, além da 46A3. |

## Critérios para a próxima rodada

- Recusar uma regressão se a matriz de IOSurface apresentar qualquer pixel diferente ou se um dos processos carregar a biblioteca errada.
- Confirmar que o consumidor de `MTLBinaryArchive` usou os três módulos, importou o cache e recebeu feedback de acerto do Vulkan para render e compute. Um arquivo com tamanho não nulo é insuficiente.
- Conferir nas duas modalidades os quadros de referência da mídia. Os contadores de cópia direta devem corresponder ao número de quadros no modo direto e permanecer zerados no caminho intermediário.
- Medir separadamente latência de primeira abertura, regime estável e memória após invalidar a sessão. Repetir em repouso para isolar o efeito de outras compilações.
- Separar resultados de simulação, execução em processo local e validação da kext em boot. Registrar explicitamente todo teste omitido.

## Referências para a retomada

- [WhateverXe-Enhanced na revisão estudada](https://github.com/rodrigosalesf/WhateverXe-Enhanced/tree/d0065a4eeb30aa97c4c4746b271c9255458bb317) e [ramo Acer com E6 e HDMI](https://github.com/rodrigosalesf/WhateverXe-Enhanced/tree/b63fc37f4eb38b862ca1247ed6f5e43a93af9ee8). A ABI privada do driver doador não pode ser transferida diretamente para o framebuffer XeGfx.
- [Display i915](https://github.com/torvalds/linux/tree/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display), [DMA-BUF](https://docs.kernel.org/driver-api/dma-buf.html) e [drm-kmod](https://github.com/freebsd/drm-kmod/tree/c16de0f9fa84f70b9551f69fde837a7f3a73c0e9).
- [ANV no Mesa](https://gitlab.freedesktop.org/mesa/mesa/-/tree/bffd91947efc1932da99aca69fc540d6d4201b0c/src/intel/vulkan) e [compilador Intel](https://gitlab.freedesktop.org/mesa/mesa/-/tree/bffd91947efc1932da99aca69fc540d6d4201b0c/src/intel/compiler).
- [MTLBinaryArchive](https://developer.apple.com/documentation/metal/mtlbinaryarchive), [cache Vulkan](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPipelineCacheData.html), [importação de memória](https://docs.vulkan.org/refpages/latest/refpages/source/VkImportMemoryHostPointerInfoEXT.html) e [Intel Media Driver](https://github.com/intel/media-driver/tree/8d86c52ce485cf134c6a6da919743273d1e34cdb).
- [Origem e licença dos casos públicos do tradutor](translator/FORK.md). O teste ignorado `native_generic_callback_table_cursor_keeps_its_store` documenta um caso de armazenamento indireto ainda recusado.
