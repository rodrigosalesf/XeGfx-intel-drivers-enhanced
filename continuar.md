# XeGfx Enhanced · roteiro de retomada

**Pausa em 30/12/2026, após a sessão 02. Começar pela sessão 03, cor por saída e VBlank.** A próxima entrega é um teste com dois framebuffers e a correção de seleção no AGDC. Reservar os testes físicos com o novo kernel para a sessão 13.

| Referência | Estado |
| --- | --- |
| Branch de trabalho | [engineering/46a3-display-sync-pm](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/tree/engineering/46a3-display-sync-pm) |
| Base de comparação | `7007e77e1b77525f27dc9ed2ff7504258c29f6a0` na `main` |
| Última alteração de código da sessão 02 | `62b2f798e604dc3cb33102a9e0329f0fc1ff40af`. O commit seguinte contém este roteiro e o relatório. |
| Estimativa de escopo | **47%** do pedido completo e **43%** dos sete pilares. [Relatório e critérios](docs/relatorio-sessao-02.md) |
| Bancada | Acer Aspire 5 A515-57, Intel ADL-H `8086:46A3`, macOS Tahoe 26.7.3 `25G342`, painel eDP CMN15F5 de 6 bpc, 1920 × 1080 |
| Sistema em uso na pausa | ACI-R1 anterior, estágio 7, suspensão bloqueada e HDMI desconectado. Nenhum candidato desta rodada foi instalado. |

## Antes de alterar o código

1. Ler [AGENTS.md](AGENTS.md), [CONTRIBUTING.md](CONTRIBUTING.md), [guia do executor](tools/tests/README.md) e o relatório. Preservar alterações locais. Confirmar a branch e conferir a diferença em relação ao último código.
2. Revalidar o dispositivo, o painel, o build do sistema e os binários carregados. A GPU isolada usa o Mesa e o kernel instalados. Conferir o UUID do plugin e o hash do tradutor em cada execução.
3. Criar uma pasta nova por execução. Registrar o defeito antes da mudança, incluir um controle válido e um caso de recusa, repetir os testes afetados com `--require` e validar o diretório com `--verify`. Evitar commits enquanto o executor coleta evidências.
4. Manter logs brutos, dumps, binários locais, chaves e cópias de recuperação fora do Git. Continuar somente na branch de desenvolvimento. Evitar acesso às coleções ativas do kernel nesta máquina (I-116). Preservar EFI, NVRAM, instalação e sessão gráfica.

```bash
git status -sb
git log -3 --oneline
git diff --stat 62b2f798e604dc3cb33102a9e0329f0fc1ff40af..HEAD
sw_vers
sysctl debug.xegfx_stage debug.xefb_sleep_info
python3 -IB tools/test.py --list
```

## Sessões concluídas

**01 · Recuperação e linha de base.** O [registro anterior](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/blob/d71f92beed2465bf96ff10d081ac3c8d51c27b7b/continuar.md) preserva os comandos originais. Foram recuperadas a política visual ACI-R1 e as correções de vistas IOSurface. Entraram o feedback Metal 4, arquivos SPIR-V com cache Vulkan, reflexão de vistas tipadas e a importação de planos de vídeo. Manter os controles por painel e por PCI.

**02 · Sincronização e estabilidade.** Entraram o executor de regressão, filas Metal 4 independentes, retenção de recursos até a conclusão, drenagem de submissões, recuperação opcional de memória, comparação de GGTT, marcas de superfície por conexão e HiDPI no Display 13 em simulação. Os testes de GPU, host e modelo têm alcances distintos. O [relatório](docs/relatorio-sessao-02.md) registra as versões e omissões.

## Sessão 03 · AGDC, HiDPI e cor por saída — próxima

**Primeira reprodução.** Em `kexts/XeGfxAGDC/nvrm-agdc.cpp`, `xegfxColourStages()` consulta o primeiro serviço encontrado e `xegfxFbcapexAnswer()` limita o índice. A nova varredura libera entradas de `gAgdcFB` antes de reconstruir a lista. Verificar o contrato do índice e a vida útil das referências. O risco é associar as capacidades de cor de uma saída a outra.

1. Rodar a linha de base abaixo com os SDKs e dependências configurados. Adicionar ao teste `k5_scaled` dois framebuffers com capacidades diferentes, ordem invertida, remoção durante a leitura, índice inválido e uma GPU desconhecida.
2. Resolver a saída pelo identificador correto de GPU e framebuffer. Manter referências válidas durante a leitura e trocar a lista sob proteção adequada. Preservar o comportamento padrão quando a identidade for incerta.
3. Revisar `xegfxagdc_scaled`, gamma, Night Shift, dithering e `kIOFBVBLInterruptType` em `kexts/XeGfxIntelFB/intelfb.cpp`. Verificar retorno ao modo nativo, restauração de WM0/SAGV, cursor, DDB e relógio fixo. Registrar separadamente o que exigir medição física.

```bash
out="$(mktemp -d)/display03"
python3 -IB tools/test.py --output "$out" --only 'xifb_*' --require 'xifb_*' \
  --require k5_scaled --require panel_depth --require visual_roundtrip \
  --require colour_coefficients --require build_intelfb --require build_agdc \
  --kext-sdk "$SDKK" --ogkm "$OGKM" --deps "$XEGFX_DEPS"
python3 -IB tools/test.py --verify "$out"
```

**Concluir quando** os testes demonstrarem isolamento entre saídas, sem referência vencida ou EDID reaproveitado após remoção, com os controles de HiDPI e as compilações de IntelFB e AGDC aprovados. Preservar pelo menos os 114 cenários e as 19 falhas intencionais atuais. Documentar o que falta medir no painel.

## Sessões seguintes

A sequência abaixo organiza o trabalho por dependência. Se uma etapa ultrapassar uma sessão, registrar a primeira pendência reproduzível e retomar a mesma etapa antes de avançar.

| Sessão | Trabalho e ponto de entrada | Critério para fechar a etapa |
| --- | --- | --- |
| **04 · HDMI, DP e áudio** | Integrar `harness/hdmi/run.sh` ao executor. Revisar `xefb_hdmi_*.h`, VBT/DDI, EDID, SCDC, TMDS e HPD. Comparar os contratos de ELD, áudio PCM e pacotes DIP do WhateverXe. Incluir DP e USB-C. | Testar troca de monitor, checksum inválido, 4K60 aceito ou recusado com modo seguro e reconexões. Reservar áudio após wake e monitor real para a matriz física. |
| **05 · Energia em repouso** | Conferir FBC, PSR1/2, DMC, DC5/DC6, RC6 e GuC SLPC. Isolar os efeitos de brilho, frequência de atualização, alimentação e apps. | Medir janelas comparáveis sem compilações e identificar o domínio da potência. Relatar residência e consumo com dispersão. A meta de cerca de 3 W exige medição. |
| **06 · IOSurface e sincronização** | Auditar `XeGfxAccel`, `plugin/`, `userland/` e `xkpi/`. Negociar Linear, Tile-Y, Tile-4 e CCS com ANV. Conferir resolve antes da leitura, cache Mach/LLC, DMA-BUF, `dma_fence`, `drm_syncobj` e timelines. | Cobrir atraso, cancelamento, reuso, produtor encerrado, duas filas e leitura por CPU. Comparar pixels em controles positivos e negativos. Contabilizar cada cópia até o consumidor. |
| **07 · Suspensão e pressão de memória** | Em `shim/` e `xkpi/`, comparar os caminhos com FreeBSD drm-kmod. Auditar `ww_mutex`, RCU, workqueues, fences, shrinker e memória wired. Revisar `xegfxpm`, GuC/HuC, PPGTT, GGTT, rails e DarkWake. | Injetar falhas de prazo, retomada parcial e concorrência no modelo. Exigir contadores equilibrados, reversão e ausência de referências perdidas. Programar pressão física e ciclos reais para a etapa controlada. |
| **08 · AIR e SPIR-V** | Em `translator/` e `plugin/`, criar casos para atomics de imagem/buffer, simdgroup e quad, descritores bindless, function constants, tessellation, mesh e object. Comparar saída com `brw` e recursos do ANV. | Validar SPIR-V, compilar e ler resultados na GPU quando suportado. Cobrir recusas e alternativas para recursos ausentes. Registrar cada instrução ainda sem tradução. |
| **09 · Metal 3/4 e memória** | Investigar ICB de render e compute, comandos gerados pelo dispositivo quando disponíveis, alternativas com compute, `MTLBinaryArchive`, `MTLHeap`, `MTLResidencySet`, sparse binding, VM_BIND e timelines. | Validar execução e leitura de volta, invalidação por dispositivo/versão, processo frio e quente, retenção e liberação. Separar comandos regravados de ICB nativo. |
| **10 · Mídia 4K/HDR** | Comparar `video/` com Intel iHD para HuC, VDBOX e VDENC. Repetir H.264, HEVC Main/Main10, VP9 e AV1 de 8/10 bits quando aplicável. Incluir 420v e x420, seek e descarte. | Repetir HDR longo com a máquina ociosa, verificar conteúdo, memória após descarte, timestamps, codificação e percurso até o player e WindowServer. |
| **11 · Aplicativos reais** | Medir WebKit/Safari, XeGfxWebKit, Chromium, Chrome, Electron, VS Code, Discord, WindowServer, Liquid Glass, CoreImage, MetalFX, editores e jogos. | Matriz por app e versão com cenas repetíveis, pixels, travamentos, latência e percentis de quadro. Identificar qual binário cada processo efetivamente carregou. |
| **12 · Portabilidade e integração** | Separar ajustes de `g15/` e políticas de painel do núcleo comum. Consolidar CI, `tools/test.py`, `AGENTS.md` e os casos omitidos. Testar outras gerações e versões do Tahoe, incluindo `25G450` ou posterior quando disponível. | Builds limpos, regressões visuais automatizadas, recusa segura em dispositivo desconhecido e lista explícita de hardware ausente. |
| **13 · Qualificação física** | Com autorização específica de implantação, confirmar backup, hashes e restauração antes de instalar. Trabalhar com uma mudança por vez e comparar com a versão anterior. | Registrar boot, versão carregada, tela, cor, VBlank, HiDPI, HDMI 4K60, áudio, hotplug, pressão, bateria, sleep completo, DarkWake e recuperação. Interromper e restaurar diante de regressão. |

## Fechamento de cada sessão

- Registrar revisão inicial e final, código alterado, comandos, versão dos artefatos, resultados, omissões e riscos. Separar compilação, simulação, GPU isolada e driver carregado.
- Atualizar o relatório e a estimativa apenas com evidência nova. Manter o histórico do roteiro e marcar a primeira tarefa da próxima sessão.
- Conferir `git diff --check`, publicar apenas a branch aprovada e comparar o hash remoto com o local. Renovar patch, evidências e hashes da entrega local.
