# XeGfx Enhanced · roteiro de retomada

**Sessão 03 encerrada em 30/12/2026. Retomar pela sessão 04, HDMI, DP e áudio.** A primeira entrega é integrar os seis testes de `harness/hdmi` ao executor. O painel eDP continua na configuração anterior. A validação física dos novos binários está prevista para a sessão 13.

| Referência | Estado |
| --- | --- |
| Branch de trabalho | [engineering/46a3-display-sync-pm](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/tree/engineering/46a3-display-sync-pm) |
| Base de comparação | `7007e77e1b77525f27dc9ed2ff7504258c29f6a0` na `main` |
| Última alteração de código da sessão 03 | `3d58840f7cc8c39945f70289111190aabeea8e6b`. O commit seguinte contém este roteiro e o relatório. |
| Estimativa de escopo | **47%** do pedido completo e **43%** dos sete pilares. [Relatório e critérios](docs/relatorio-sessao-03.md) |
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
git diff --stat 3d58840f7cc8c39945f70289111190aabeea8e6b..HEAD
sw_vers
sysctl debug.xegfx_stage debug.xefb_sleep_info
python3 -IB tools/test.py --list
```

## Sessões concluídas

**01 · Recuperação e linha de base.** O [registro anterior](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/blob/d71f92beed2465bf96ff10d081ac3c8d51c27b7b/continuar.md) preserva os comandos originais. Foram recuperadas a política visual ACI-R1 e as correções de vistas IOSurface. Entraram o feedback Metal 4, arquivos SPIR-V com cache Vulkan, reflexão de vistas tipadas e a importação de planos de vídeo. Manter os controles por painel e por PCI.

**02 · Sincronização e estabilidade.** Entraram o executor de regressão, filas Metal 4 independentes, retenção de recursos até a conclusão, drenagem de submissões, recuperação opcional de memória, comparação de GGTT, marcas de superfície por conexão e HiDPI no Display 13 em simulação. Os testes de GPU, host e modelo têm alcances distintos. O [relatório](docs/relatorio-sessao-02.md) registra as versões e omissões.

**03 · AGDC, HiDPI, EDID e VBlank.** O [relatório da sessão 03](docs/relatorio-sessao-03.md) registra as reproduções e os limites. O AGDC passou a identificar cada saída pela GPU e pelo índice, mantendo referências durante consultas. O IntelFB limita o EDID à conexão local e preserva o VBlank pendente quando um segundo cliente se registra. Os testes no notebook cobriram 118 cenários de framebuffer, 21 falhas induzidas detectadas, 47 verificações de AGDC e 38 de VBlank. O Accel ainda usa a posição lógica 4 no caminho Intel. O teste de cor com duas saídas usa serviços simulados.

## Sessão 04 · HDMI, DisplayPort e áudio — próxima

1. Executar o teste isolado abaixo. Seus seis programas cobrem DDC, relógio, catálogo, pacotes de temporização, ELD e extensões. Registrar o conjunto em `tools/xe_test_jobs.py` e testar os requisitos em `runner_contract`. Fazer o executor falhar se algum programa deixar de executar ou falhar. Guardar os casos que já passam.
2. Comparar `kexts/XeGfxIntelFB/xefb_hdmi_*.h` com os contratos de `kern_hdmi_audio_payload.hpp` e `kern_hdmi_dip_transaction.hpp` no acervo Acer do WhateverXe. Conferir VBT/DDI, HPD, EDID/CTA, SCDC e limites TMDS. Identificar primeiro um defeito reproduzível com um controle válido. Usar um teste de recusa antes de aplicar a correção.
3. Simular a troca entre monitores A e B com extensões e áudio diferentes. Verificar descarte de EDID e ELD, checksum ruim, áudio PCM e pacotes DIP, reconexão e falhas em cada etapa. Separar HDMI, DP e USB-C. Preservar o painel interno e revalidar se a associação lógica no Accel permite encaminhar a cor para uma segunda saída. Manter o caminho seguro se a associação for incerta.
4. Validar os limites para 4K60 e a volta a um modo seguro quando o link não comportar a configuração. Repetir os testes da sessão 03 e as compilações afetadas. Diferenciar suporte demonstrado no modelo, código integrado e recursos ainda sem implementação. Reservar monitor externo, áudio após wake e hotplug físico para teste autorizado.

```bash
bash harness/hdmi/run.sh
out="$(mktemp -d)/display04"
python3 -IB tools/test.py --output "$out" --only 'xifb_*' --require 'xifb_*' \
  --require k5_scaled --require panel_depth --require visual_roundtrip \
  --require colour_coefficients --require build_intelfb --require build_agdc \
  --require runner_contract --kext-sdk "$SDKK" --ogkm "$OGKM" --deps "$XEGFX_DEPS"
python3 -IB tools/test.py --verify "$out"
```

**Para fechar a etapa**, incluir o novo teste HDMI como obrigatório na rodada final, mostrar que as saídas permanecem independentes após reconexão e documentar a capacidade real e as recusas por transporte. Se surgir um bloqueio, registrar a primeira reprodução pendente e o último resultado válido.

**Pendência já isolada para a sessão 07.** No modelo Acer, forçar `+modesleep=3` sem a máscara de recuperação resulta nas mesmas 198 falhas na base e no código da sessão 03. Com a configuração do [guia do simulador](tools/tests/README.md#output-identity-and-vblank), foram 1.004 quadros, oito treinamentos e zero falhas. Conferir as precondições de energia antes de interpretar os resultados. Manter a suspensão real bloqueada nesta bancada.

## Sessões seguintes

A sequência abaixo organiza o trabalho por dependência. Se uma etapa ultrapassar uma sessão, registrar a primeira pendência reproduzível e retomar a mesma etapa antes de avançar.

| Sessão | Trabalho e ponto de entrada | Critério para fechar a etapa |
| --- | --- | --- |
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
