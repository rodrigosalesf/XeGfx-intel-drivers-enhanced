# XeGfx Enhanced · relatório da sessão 02

**30/12/2026 · 47% do escopo original estimado, ante 33% na sessão 01.** O avanço mais bem demonstrado na GPU foi liberar uma fila Metal 4 bloqueada por meio de um produtor em outra fila e preservar os recursos usados até a conclusão. A nova opção HiDPI passou na simulação. Sua qualidade visual ainda precisa ser verificada na tela.

A [branch de desenvolvimento](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/tree/engineering/46a3-display-sync-pm) parte de `7007e77`. Esta etapa vai do fechamento `d71f92b` até o código `62b2f798e604dc3cb33102a9e0329f0fc1ff40af`. O [roteiro por sessão](../continuar.md) detalha a retomada.

## Como estimei o avanço

Os nove blocos têm o mesmo peso. A escala atribui 0 a nenhuma entrega funcional, 25 a uma parte implementada, 50 a uma parte importante testada, 75 à maior parte implementada com integração pendente e 100 à conclusão verificada. A soma passou de 300 para **425 de 900 pontos**. Somente os sete pilares passaram de 175 para **300 de 700 pontos**, ou **43%**. Os 53% restantes do pedido completo expressam escopo estimado. Horas, desempenho, estabilidade em produção e probabilidade de boot exigem medidas próprias.

| Bloco | Sessão 01 | Sessão 02 | Base da avaliação e principal pendência |
| --- | ---: | ---: | --- |
| Recuperação do patch | 75% | 75% | ACI-R1 recuperado com proteções de painel. Falta qualificar o conjunto no boot. |
| Estudo do WhateverXe | 50% | 50% | Executor e contratos de teste adaptados. Restam HDMI, áudio e revisão do acervo E1–E6. |
| 1 · IOSurface | 50% | 50% | Vistas graváveis e marcas por conexão. Faltam CCS, cache e fences até o consumidor. |
| 2 · Display | 25% | 50% | HiDPI integrado ao IntelFB e testado no modelo. Faltam cor por saída, VBlank e monitores reais. |
| 3 · Energia | 0% | 25% | Drenagem e restauração opcional de GGTT. Faltam firmware, suspensão completa e medição de 3 W. |
| 4 · Metal e AIR | 25% | 50% | Filas, residência, cache e descritores. Restam ICB, memória esparsa, cobertura AIR e apps. |
| 5 · Shim XNU | 0% | 25% | Recuperação opcional de memória. Faltam pressão física e concorrência prolongada. |
| 6 · Mídia | 50% | 50% | Decodificação, codificação e IOSurface. Falta rastrear o percurso completo e repetir HDR longo. |
| 7 · Arquitetura e testes | 25% | 50% | Executor, pré-requisitos, evidências e guia. Restam isolamento de placa, outras gerações e CI. |

## O que entrou na sessão 02

| Revisão | Entrega |
| --- | --- |
| `2ffaf93` | `AGENTS.md`, `tools/test.py` e registro de testes com pré-requisitos, limites de tempo, seleção obrigatória e verificação dos artefatos. |
| `96bea7f` | Vinculação das gravações no envio e isolamento das esperas entre filas Metal 4. |
| `75f5dbd` e `d0ae328` | Retenção de buffers, texturas e membros de heaps do conjunto confirmado até o término na GPU. Listas ANV com alternativa conservadora. Ajuste do teste de liberação para esvaziar o pool de autorelease. |
| `3f76f55` | A última referência de submissão ou de energia acorda o código que aguarda a suspensão. Há prazo e reversão em caso de falha. |
| `c966f93` | [Pressão de memória](xg_pressure.md) via KPI pública do XNU. `xegfxreclaim` fica em 0 por padrão. O modo 1 observa e o modo 2 recupera páginas livres do pool e aciona o shrinker do i915. |
| `d862b05` | `xegfxggttfull=1` compara todas as entradas salvas e restaura somente divergências. A amostragem continua padrão. O modelo detectou cinco perdas entre sondagens. |
| `e345fbf` | `xegfxsurfsync=1` negocia marcas por conexão. A 33ª superfície ativa é recusada sem expulsar outra. Um timeout preserva a marca. O fechamento do cliente libera a propriedade. O plugin aguarda localmente se o pedido for recusado. |
| `62b2f79` | `xeintelfbhidpi=1` valida relógio, layout e orçamento de buffers em Display 13. Restaura os limites de plano e cursor, inclusive SAGV, ao voltar ao nativo. O recurso segue desligado por padrão. |

## Resultados no notebook

A bancada usou macOS 26.7.3, build `25G342`, Intel `8086:46A3` e o Mesa e as kexts já instalados. Foram verificados oito diretórios de evidências. As seleções se sobrepõem e foram realizadas em diferentes revisões durante o desenvolvimento. Cada manifesto registra a revisão, o estado da árvore e as entradas aplicáveis.

| Execução | Resultado | Alcance |
| --- | --- | --- |
| `host2` | 79 grupos aprovados | Seleção habilitada no host. Inclui builds e o simulador anterior à mudança final. |
| `gpu2` | 8 grupos aprovados | GPU física em processos isolados, com a versão do plugin anterior a `e345fbf`. |
| `rust1` | 2.523 testes do tradutor e 55 do wrapper aprovados | Um caso do tradutor e quatro do wrapper ignorados. |
| `pressure1`, `pmcheck`, `resconfirm` | 9, 7 e 2 grupos aprovados | Contratos de memória, energia e confirmação de residência. |
| `surface1` | 10 grupos aprovados | Plugin atualizado, 17 casos visuais e de compute, comunicação de 256 palavras entre filas e 73 verificações de residência em três configurações. O seletor 8 da nova kext foi testado em host. |
| `display13` | 15 grupos aprovados | 114 de 114 execuções do simulador sem falha. As 19 regressões inseridas foram detectadas, inclusive desvio de relógio, SAGV e restauração do cursor. |

**Display.** O painel físico é 1920 × 1080, com totais 2250 × 1132 e pixel clock de 152,84 MHz. O modelo aceitou buffers de 2560 × 1440 e 2880 × 1620 a 60 Hz e recusou 3200 × 1800 e 4K nessa configuração. O painel permaneceu no modo instalado. Na sessão 01, a divergência de pixels do teste de transição caiu de 470.016 para zero em 1.271.808, com reaparecimento dos erros no controle negativo.

**Pipelines.** O arquivo de 9.121 bytes continha três módulos SPIR-V e 6.623 bytes de cache Vulkan. Um segundo processo importou o cache e leu 64 valores de compute e 4.096 pixels sem divergência. Ainda há tradução de AIR. O ANV observado expôs Vulkan 1.4.363 e não anunciou mesh, task ou comandos gerados pelo dispositivo no teste.

**Vídeo.** Houve 600 quadros decodificados com igualdade bit a bit, metade no caminho direto e metade com intermediário, entre H.264, HEVC Main/Main10, VP9 e AV1. A codificação produziu 60 quadros H.264 e 60 HEVC. No caminho direto a GPU transfere para a IOSurface importada. Outras cópias até o monitor continuam em investigação. Os 9.000 quadros Main10 PQ em x420 pertencem à sessão 01. A rodada longa de HDR ficou para a sessão 10.

**Kernel e energia.** O núcleo compilou 425 de 425 unidades, com ligação offline e assinatura ad hoc. A verificação de licença não indicou dependência GPL-only. IntelFB, AGDC e Accel também foram compilados e assinados localmente. A amostragem de frequência durante builds confirmou SLPC ativo. Ela não mede consumo em repouso nem residência em RC6.

**Limites.** A seleção de host excluiu `gc6_guard` em tela ativa e `llvm_alone` por dependência ausente. Os cinco casos Rust ignorados permanecem em aberto. A conferência de hashes dos 11 arquivos instalados não mostrou alteração. Não houve instalação, gravação em EFI ou NVRAM, reinicialização ou suspensão física. Falta validar no sistema carregado a sincronização com WindowServer, pressão real, retorno de áudio HDMI, 4K60, autonomia e estabilidade em outros dispositivos.

## Referências de implementação

Os contratos foram adaptados do [WhateverXe-Enhanced](https://github.com/rodrigosalesf/WhateverXe-Enhanced/tree/d0065a4eeb30aa97c4c4746b271c9255458bb317). A revisão de Display 13 consultou as interfaces de [CDCLK do i915](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/intel_cdclk.c#L1405) e de [watermarks dos planos](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/skl_universal_plane.c#L852). Respeitar as fronteiras de licença do projeto ao ampliar a cobertura.
