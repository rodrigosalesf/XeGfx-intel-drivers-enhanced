# XeGfx Enhanced · roteiro de retomada

**Retomar pela sessão 06B · integridade da bancada e primeiro sinal HDMI.** A [sessão 06](docs/relatorio-sessao-06.md) implementou o transmissor manual de 1080p60 e a sincronização de duas filas. A instalação parou antes da troca. O ACI-R1 segue ativo. Não iniciar outra instalação enquanto persistirem leituras incompletas no macOS.

| Referência | Estado |
| --- | --- |
| Branch de trabalho | [engineering/46a3-display-sync-pm](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/tree/engineering/46a3-display-sync-pm) |
| Base de comparação | `7007e77e1b77525f27dc9ed2ff7504258c29f6a0` na `main` |
| Código testado | `a20a937cb0bc42c65c9c1677b091620b60351627` nas kexts e no plugin. `cdbec600383de9ecd01ed00260e914dbe067e98a` no inventário passivo. |
| Estimativa de escopo | **50%** do pedido completo e **42,86%** dos sete pilares. [Relatório e critérios](docs/relatorio-sessao-06.md#progresso) |
| Bancada | Acer Aspire 5 A515-57, Intel ADL-H `8086:46A3`, subsistema `1025:1616`, macOS 26.7.3 `25G342`, painel eDP CMN15F5 de 6 bpc, 1920 × 1080 |
| Última observação | ACI-R1, estágio 7. HPD B alto, relógio B desligado, apenas o eDP online. Sem som HDMI. Os hashes do par e da coleção original foram reconferidos. |

Os manifestos da bancada usam as revisões locais `62f7788` e `7e6e026`. O conteúdo de cada árvore foi comparado com a revisão pública correspondente. A tabela acima usa as revisões do GitHub.

## Prioridades para quem assumir

1. **P0 · Saúde do notebook.** Houve leitura curta durante o preparo das referências da Apple e em utilitários do sistema. Preservar o trabalho e os backups. Confirmar integridade e leitura completa em sessão estável antes de usar compiladores, coleções ou privilégios. Não repetir a tentativa de montagem do snapshot ativo. O registro privado do notebook detalha o ponto de parada.
2. **P1 · Colocar a imagem de teste no disco com segurança.** Verificar o par anterior, o contrato ACI-R1 e a recuperação. Preparar e inspecionar a coleção fora do caminho ativo, preservando todas as demais kexts. Conferir as assinaturas e os hashes após qualquer troca. A autorização foi para o par com cópia e recuperação validadas, sem reiniciar ou alterar EFI ou NVRAM. Nunca injetar kext de vídeo em uso.
3. **P2 · Somente após boot posterior pelo responsável.** Confirmar os UUIDs carregados e a tela interna. Executar o [roteiro de 1080p60](harness/hdmi/README.md#manual-1080p60-transmitter). Registrar primeiro o motivo de recusa ou o novo EDID. Avançar para barras, depois espelhamento, somente com painel estável. Uma imagem física precisa de confirmação do monitor. Manter áudio e 4K como provas distintas.
4. **P3 · Demais frentes.** Revalidar o reuso de superfícies, seguir para RC6 e pressão de memória na sessão 07 e manter as demais etapas da tabela. A sessão 06 não habilitou compressão CCS, ICB nativo nem suspensão real.

### Regressão mínima em ambiente estável

Usar as dependências do [guia de testes](tools/tests/README.md). O conjunto abaixo exercita o diagnóstico, o transmissor simulado, as esperas de superfície e as kexts. Usar uma pasta inédita.

```bash
out="$(mktemp -d)/xe06b"
python3 -IB tools/test.py --fixtures --only xe_surface --require xe_surface \
  --require xe_boost_timer --require xe_boost --require xe_flippause \
  --require xifb_sim --require xifb_hdmi --require xifb_hdmi_probe \
  --require xifb_vblank --require xg_pm_gates --require xg_pm_down \
  --require build_intelfb --require build_accel --require runner_contract \
  --kext-sdk "$SDKK" --ogkm "$OGKM" --output "$out"
python3 -IB tools/test.py --verify "$out"
```

## Antes de alterar o código

1. Ler [AGENTS.md](AGENTS.md), [CONTRIBUTING.md](CONTRIBUTING.md), [guia do executor](tools/tests/README.md) e o relatório. Preservar alterações locais. Confirmar a branch e conferir a diferença em relação ao último código.
2. Revalidar o dispositivo, o painel, o build do sistema e os binários carregados. A GPU isolada usa o Mesa e o kernel instalados. Conferir o UUID do plugin e o hash do tradutor em cada execução.
3. Criar uma pasta nova por execução. Registrar o defeito antes da mudança, incluir um controle válido e um caso de recusa, repetir os testes afetados com `--require` e validar o diretório com `--verify`. Evitar commits enquanto o executor coleta evidências.
4. Manter logs brutos, dumps, binários locais, chaves e cópias de recuperação fora do Git. Continuar somente na branch de desenvolvimento. Evitar acesso às coleções ativas do kernel nesta máquina (I-116). Preservar EFI, NVRAM, instalação e sessão gráfica.

```bash
git status -sb
git log -3 --oneline
git diff --stat cdbec600383de9ecd01ed00260e914dbe067e98a..HEAD
sw_vers
sysctl debug.xegfx_stage debug.xefb_sleep_info
python3 -IB tools/test.py --list
```

## Sessões concluídas

**01 · Recuperação e linha de base.** O [registro anterior](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/blob/d71f92beed2465bf96ff10d081ac3c8d51c27b7b/continuar.md) preserva os comandos originais. Foram recuperadas a política visual ACI-R1 e as correções de vistas IOSurface. Entraram o feedback Metal 4, arquivos SPIR-V com cache Vulkan, reflexão de vistas tipadas e a importação de planos de vídeo. Manter os controles por painel e por PCI.

**02 · Sincronização e estabilidade.** Entraram o executor de regressão, filas Metal 4 independentes, retenção de recursos até a conclusão, drenagem de submissões, recuperação opcional de memória, comparação de GGTT, marcas de superfície por conexão e HiDPI no Display 13 em simulação. Os testes de GPU, host e modelo têm alcances distintos. O [relatório](docs/relatorio-sessao-02.md) registra as versões e omissões.

**03 · AGDC, HiDPI, EDID e VBlank.** O [relatório da sessão 03](docs/relatorio-sessao-03.md) registra as reproduções e os limites. O AGDC passou a identificar cada saída pela GPU e pelo índice, mantendo referências durante consultas. O IntelFB limita o EDID à conexão local e preserva o VBlank pendente quando um segundo cliente se registra. Os testes no notebook cobriram 118 cenários de framebuffer, 21 falhas induzidas detectadas, 47 verificações de AGDC e 38 de VBlank. O Accel ainda usa a posição lógica 4 no caminho Intel. O teste de cor com duas saídas usa serviços simulados.

**04 · HDMI 4K60 e áudio.** O [relatório da sessão 04](docs/relatorio-sessao-04.md) separa o código integrado dos contratos em simulação. O Accel protege a posição do painel. O IntelFB dispõe de leitura opcional da rota VBT, desligada por padrão. Dez programas HDMI cobrem EDID, E-DDC, SCDC, troca de monitor, conversor HDA, LPCM, ELD e DIP. A regressão fechou com 83 tarefas aprovadas e 13 omitidas. [Guia de reprodução](harness/hdmi/README.md). O notebook mostrou apenas o painel interno, sem saída de áudio HDMI. O encerramento antecipado deixou a rodada isolada de GPU e a cadência sem repetição nesta sessão.

## Sessão 04B · Primeira integração HDMI no Alder Lake

O [relatório da sessão 04B](docs/relatorio-sessao-04b.md) compara a [issue #11](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/11) e os PRs [#12](https://github.com/rodgod-rr/XeGfx-intel-drivers/pull/12), [#24](https://github.com/rodgod-rr/XeGfx-intel-drivers/pull/24) e [#31](https://github.com/rodgod-rr/XeGfx-intel-drivers/pull/31) com o fork. O perfil do Dell Tiger Lake presume outro relógio. No Acer, o painel usou DPLL1, com DPLL0 desligado e a metade inferior do DBUF ocupada pelo painel e cursor. No banco B, manter faixas globais separadas dos índices relativos do MBUS. A leitura de presença com cabo não demonstrou uma transição de hotplug.

O IntelFB recebeu um [diagnóstico manual de EDID](harness/hdmi/README.md#manual-acer-diagnostic) limitado ao subsistema `1025:1616` e desligado por padrão. A prova de 1080p60 usou EDID sintético. Os testes de relógio e reversão usaram registradores simulados. O ACI-R1 instalado continua sem publicar monitor ou som pela porta. Preservar o painel e o estado da máquina.

A revisão final passou em 86 tarefas distintas, incluindo 155 cenários de framebuffer, detecção de 26 falhas induzidas e 17 casos visuais na GPU isolada. As três séries de cadência mediram o painel interno com o sistema anterior. Dez tarefas condicionais ficaram de fora. Os 11 arquivos instalados conferidos mantiveram seus hashes.

### O que o mantenedor confirmou na issue #14

- [24/12/2026 · primeiro relato do 46A3](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14#issuecomment-8034103677). O Acer de Rodrigo foi a primeira máquina com esse identificador reportada ao mantenedor. Ele usava Display 12 e pediu ajuda para validar o Display 13.
- [Correção visual creditada a Rodrigo](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14#issuecomment-8043287527). O driver preenchia 33 das 129 entradas da tabela de linearização do Display 13. O mantenedor confirmou a correção para toda a geração, ativa por padrão [desde 0.3.0 e em 0.3.1](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14#issuecomment-8123607428). Preservar essa correção e distinguir os ajustes adicionais do fork.
- [PIPE_MISC ficou opcional](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14#issuecomment-8055774675). Para uma futura comparação autorizada, fotografar o mesmo gradiente com brilho e câmera fixos, sem `xegfxagdc_fbcapex=0`, primeiro com o driver original e depois variando apenas `debug.xefb_pipe_misc=1`. A alternativa de boot é `xeintelfbpipemisc=1`. As opções `xeaccel_boost` e `xegfx_vm_pool` já existiam no projeto original. Medir os efeitos separadamente na futura comparação física. Na 05 os ajustes ficaram fixos.
- O encerramento da [issue #14](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14) tratou da correção visual. Na conversa de dezembro, o foco do HDMI era Tiger Lake e a DDI B do Acer era candidata a testes posteriores. O reinício da GPU após repouso ainda aguardava testes segundo o mantenedor. Rever [#6](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/6) e [#15](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/15) na sessão 07.

## Sessão 05 · Energia e temporizador

O [relatório da sessão 05](docs/relatorio-sessao-05.md) registra 12 trabalhos aprovados e os limites da medição. Em seis janelas de um minuto, o driver instalado indicou boost em 228 de 242 consultas. A segunda série registrou 98 ativações. O candidato limita a duração do pedido e protege a restauração. Continua pendente medir efeito real, separar carga de fundo e conferir RC6, FBC, PSR e DC5/DC6. A meta de 3 W permanece aberta.

**Ponto de retorno.** Antes de alterar `xeaccel_boost` ou `xegfx_vm_pool`, medir cada ajuste isoladamente sob condições equivalentes. Registrar o limiar, retenção, limite, tela, brilho, HDMI, áudio, processos, alimentação e temperatura. A descarga do notebook inteiro é um domínio diferente de RAPL e da tomada. Não usar a diferença entre séries da 05 como ganho.

**Sessão 12 · Continuação HDMI.** Partir dos resultados da 06B. A reserva dinâmica pelo i915 e a cópia linear da 06 ainda exigem validação física. Conferir os limites da GGTT e a estabilidade do DDC. Revisar a PHY, o relógio livre, a saída B, a superfície e a publicação em IntelFB, AGDC e Accel. Começar com o modo anunciado de 1080p60, depois 4K30 e 4K60 com limite TMDS e SCDC. Vincular HDA, pino, conversor, ELD, DIP e PCM estéreo 48 kHz/16 bits à mesma conexão. Invalidar o estado após remoção e retomada. Manter DP e USB-C em caminhos próprios.

**Sessão 13 · Provas físicas com autorização específica.** Testar em etapas, primeiro o VBT e o EDID externo, depois sinal real, som e hotplug. Registrar imagem e áudio após repouso antes e depois de reconectar o cabo. Confirmar a frequência recebida pelo monitor. Reproduzir conteúdo em 4K não comprova transmissão em 4K60.

**Pendência já isolada para a sessão 07.** No modelo Acer, forçar `+modesleep=3` sem a máscara de recuperação resulta nas mesmas 198 falhas na base e no código da sessão 03. Com a configuração do [guia do simulador](tools/tests/README.md#output-identity-and-vblank), foram 1.004 quadros, oito treinamentos e zero falhas. Conferir as precondições de energia antes de interpretar os resultados. Manter a suspensão real bloqueada nesta bancada.

## Sessão 06 · Implementação e primeiro candidato

A regressão ampla passou em 84 trabalhos. O modelo concluiu 169 cenários e detectou os 30 defeitos injetados. A GPU isolada aprovou os cinco trabalhos selecionados. As 21 verificações de inventário incluem coerência do contador de quadros e associação do codec ao controlador certo. Os manifestos incluem os casos que reproduziram o defeito antes da correção.

O IntelFB e o Accel da branch oferecem um transmissor manual para o Acer. A cópia da tela usa a CPU. O Accel local de teste preserva a interface ACI-R1. O código de duas filas e o plugin corrigido continuam em validação separada. O [relatório da 06](docs/relatorio-sessao-06.md) distingue as duas revisões.

## Roadmap das sessões 06B a 13

A sequência abaixo organiza o trabalho por dependência. Se uma etapa ultrapassar uma sessão, registrar a primeira pendência reproduzível e retomar a mesma etapa antes de avançar.

| Sessão | Trabalho e ponto de entrada | Critério para fechar a etapa |
| --- | --- | --- |
| **06B · HDMI no Acer** | Seguir P0 a P2. Confirmar integridade de leitura do macOS, recuperação e preparação da coleção. Conferir o par após boot posterior, rota VBT e DDC. | Registrar primeiro bloqueio ou imagem de barras e de espelhamento 1080p60 no monitor. Validar painel interno, retirada do cabo, parada e liberação da memória. |
| **06C · Superfície até o consumidor** | Ampliar a prova de duas filas. Negociar Linear, Tile-Y, Tile-4 e CCS com ANV. Conferir resolve, cache Mach/LLC, DMA-BUF, `dma_fence`, `drm_syncobj` e timelines. | Provar cancelamento e reuso com o consumidor real, comparar pixels e contar todas as cópias. |
| **07 · Suspensão e pressão de memória** | Em `shim/` e `xkpi/`, comparar os caminhos com FreeBSD drm-kmod. Auditar `ww_mutex`, RCU, workqueues, fences, shrinker e memória wired. Revisar `xegfxpm`, GuC/HuC, PPGTT, GGTT, rails e DarkWake. | Injetar falhas de prazo, retomada parcial e concorrência no modelo. Exigir contadores equilibrados, reversão e ausência de referências perdidas. Programar pressão física e ciclos reais para a etapa controlada. |
| **08 · AIR e SPIR-V** | Em `translator/` e `plugin/`, criar casos para atomics de imagem/buffer, simdgroup e quad, descritores bindless, function constants, tessellation, mesh e object. Comparar saída com `brw` e recursos do ANV. | Validar SPIR-V, compilar e ler resultados na GPU quando suportado. Cobrir recusas e alternativas para recursos ausentes. Registrar cada instrução ainda sem tradução. |
| **09 · Metal 3/4 e memória** | Investigar ICB de render e compute, comandos gerados pelo dispositivo quando disponíveis, alternativas com compute, `MTLBinaryArchive`, `MTLHeap`, `MTLResidencySet`, sparse binding, VM_BIND e timelines. | Validar execução e leitura de volta, invalidação por dispositivo/versão, processo frio e quente, retenção e liberação. Separar comandos regravados de ICB nativo. |
| **10 · Mídia 4K/HDR** | Comparar `video/` com Intel iHD para HuC, VDBOX e VDENC. Repetir H.264, HEVC Main/Main10, VP9 e AV1 de 8/10 bits quando aplicável. Incluir 420v e x420, seek e descarte. | Repetir HDR longo com a máquina ociosa, verificar conteúdo, memória após descarte, timestamps, codificação e percurso até o player e WindowServer. |
| **11 · Aplicativos reais** | Medir WebKit/Safari, XeGfxWebKit, Chromium, Chrome, Electron, VS Code, Discord, WindowServer, Liquid Glass, CoreImage, MetalFX, editores e jogos. | Matriz por app e versão com cenas repetíveis, pixels, travamentos, latência e percentis de quadro. Separar a variação de um nível no primeiro quadro da 04B dos quadros estabilizados. Identificar qual binário cada processo efetivamente carregou. |
| **12 · Portabilidade e integração** | Concluir a integração HDMI descrita acima. Separar ajustes de `g15/` e políticas de painel do núcleo comum. Consolidar CI, `tools/test.py`, `AGENTS.md` e os casos omitidos. Testar outras gerações e versões do Tahoe, incluindo `25G450` ou posterior quando disponível. | Builds limpos, regressões visuais automatizadas, recusa segura em dispositivo desconhecido e lista explícita de hardware ausente. |
| **13 · Qualificação física** | Com autorização específica de implantação, confirmar backup, hashes e restauração antes de instalar. Trabalhar com uma mudança por vez e comparar com a versão anterior. | Registrar boot, versão carregada, tela, cor, VBlank, HiDPI, HDMI 4K60, áudio, hotplug, pressão, bateria, sleep completo, DarkWake e recuperação. Interromper e restaurar diante de regressão. |

## Fechamento de cada sessão

- Registrar revisão inicial e final, código alterado, comandos, versão dos artefatos, resultados, omissões e riscos. Separar compilação, simulação, GPU isolada e driver carregado.
- Atualizar o relatório e a estimativa apenas com evidência nova. Manter o histórico do roteiro e marcar a primeira tarefa da próxima sessão.
- Conferir `git diff --check`, publicar apenas a branch aprovada e comparar o hash remoto com o local. Renovar patch, evidências e hashes da entrega local.
