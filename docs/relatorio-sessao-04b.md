# Sessão 04B · HDMI nativo no Acer 46A3

**30 de dezembro de 2026 · [Roteiro](../continuar.md) · [Sessão 04](relatorio-sessao-04.md)**

**Com o cabo conectado, o Acer indicou presença na DDI B. O relógio da saída estava desligado.** O macOS continuou mostrando somente o painel interno e nenhuma saída de áudio HDMI. A sessão entregou o primeiro caminho de leitura externa no IntelFB e o cálculo de recursos para 1080p60. A nova kext foi compilada e testada em simulação. O notebook continuou com o ACI-R1.

A revisão inicial foi [74b285e](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/74b285ecf6bd77fceceb6cfa692d202a04f40dfe). A revisão dos testes finais foi [4f79ba7](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/4f79ba74f08a9bdbdfb2a8fdc9ddcc8fc98e811e). A base de comparação do projeto permanece em `7007e77`.

## O que o cabo permitiu verificar

| Observação no Acer Aspire 5 A515-57 | Interpretação |
| --- | --- |
| Intel `8086:46A3`, subsistema `1025:1616`, macOS 26.7.3 `25G342`, estágio 7 | O caminho de diagnóstico exige a identidade PCI e o provedor correto. A propriedade de identificação exposta no registro, sozinha, era insuficiente. |
| Três amostras iguais com HPD B alto, detector habilitado, buffer B ocioso e relógio de B bloqueado | Há sinal de presença. Faltou uma amostra de HPD com o cabo fora para medir uma transição. Não houve leitura do EDID externo físico. |
| Painel CMN15F5 de 6 bpc em 1920 × 1080, `PIPE_MISC` em `0x01800150` | A tela interna manteve a configuração observada. O teste não mediu qualidade de cor. |
| Painel em DPLL1, DPLL0 desligado, MBUS separado. Plano A nos blocos 0–2011 e cursor em 2012–2047 | A simulação escolheu DPLL0 e os blocos 2048–4095 para B. Nenhum desses recursos foi reservado ou reprogramado no notebook. |
| Um codec HDA enumerado, nenhum codec de display Intel identificado. Áudio integrado e Bluetooth, ambos estéreo a 44,1 kHz | O valor textual de `hda-gfx` coincidiu em dois candidatos PCI. Ainda faltam vínculo físico, pino e conversor. A consulta ao AppleGFXHDA foi inconclusiva. O diagnóstico distingue Bluetooth de HDMI. |

O inventário comum usa [`tools/hdmi_probe.py`](../tools/hdmi_probe.py). A opção `--adlp-status` consulta duas vezes dez registradores de estado por meio do seletor de diagnóstico existente. Em uma leitura completa, o seletor volátil `debug.xefb_reg` termina em SDEISR. Não há escrita em registradores de hardware nessa consulta. GMBUS2 ficou de fora porque sua leitura pode tomar o semáforo. Não houve troca de modo, ativação do novo comando DDC, instalação, reinício, repouso físico, alteração da EFI ou da NVRAM.

## O que foi reaproveitado

| Referência comparada | Decisão de engenharia |
| --- | --- |
| [Issue #11](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/11) e [PR #12](https://github.com/rodgod-rr/XeGfx-intel-drivers/pull/12), `49ffb41` integrado em `f81b79e` | O colaborador relatou imagem e som no Dell Inspiron 5510 Tiger Lake. O PR incorporou seis cabeçalhos portáteis e os testes. A [main original consultada](https://github.com/rodgod-rr/XeGfx-intel-drivers/tree/8df8dc453d528fe5a8dfc71048c6ca49d66ba5e8) tinha 35 commits a mais que a base do fork, os mesmos seis cabeçalhos e nenhum acionamento de HDMI no IntelFB. |
| [PR #24](https://github.com/rodgod-rr/XeGfx-intel-drivers/pull/24), `aafbf2c`, e [PR #31](https://github.com/rodgod-rr/XeGfx-intel-drivers/pull/31), `7148fb9`, ambos em rascunho na consulta | Revisados o protocolo GMBUS e o controle de publicação. A admissão do [Dell](https://github.com/ClaudevanAndrade/XeGfx-intel-drivers/blob/7148fb9181c11ace660a05cb5ce970baf1812b26/kexts/XeGfxIntelFB/xefb_hdmi_profile.h) exige `9A49` revisão 3, `1028:0B24`. O [controle de B](https://github.com/ClaudevanAndrade/XeGfx-intel-drivers/blob/7148fb9181c11ace660a05cb5ce970baf1812b26/kexts/XeGfxIntelFB/xefb_hdmi_pipe.h) presume DPLL0 no painel e DPLL1 para HDMI, com outra distribuição de DBUF. Importar esses valores no Acer colocaria o painel em risco. O teste físico relatado em `ddcea07` vale para o Dell. |
| [Correção na issue #51](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/51#issuecomment-8231012518) e [drm-kmod `c16de0f`](https://github.com/freebsd/drm-kmod/blob/c16de0f9fa84f70b9551f69fde837a7f3a73c0e9/drivers/gpu/drm/i915/gt/intel_ggtt.c#L786) | Uma superfície fixa em `0xFEF00000` pode sobrepor a reserva do HuC. O teste exclui os 18 MiB superiores e a superfície primária. A alocação deverá passar pelo [mapeador i915](../xkpi/src/i915/xg_i915_exec.c) com `drm_mm`. O teste de faixa não concede uma reserva. |
| [i915 VBT](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/intel_bios.c#L2236), [DBUF](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/skl_watermark.c#L1033) e [DPLL](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/intel_dpll_mgr.c#L2609) em `7d0a66e` | Respeitar a interpretação de DDC 3 como TC1, a divisão de DBUF com A e B e a correção da parte fracionária do relógio de referência de 38,4 MHz. |
| [WhateverXe `b63fc37`](https://github.com/rodrigosalesf/WhateverXe-Enhanced/tree/b63fc37f4eb38b862ca1247ed6f5e43a93af9ee8) e [evidência de áudio](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/b63fc37f4eb38b862ca1247ed6f5e43a93af9ee8/docs/V1-HDMI-ROUTE-EVIDENCE.md) | Repetidos cinco programas C++ com sanitizadores e 41 testes Python de inventário e reconexão. Separar topologia, propriedade, relógio, ELD e estado do áudio. As [referências e licenças](../licenses/XeGfx-HDMI-references.txt) incluem as revisões de retomada e seleção de rota. |

## Implementação e limites

1. **Admissão da placa.** A [política do Acer](../kexts/XeGfxIntelFB/xefb_hdmi_acer.h) ficou separada do leitor. O diagnóstico exige autorização de boot e solicitação privilegiada. A rota deve vir do VBT íntegro, com uma única DDI B nativa em DDC 2. Essa condição ainda precisa ser confirmada no firmware do notebook. VBT truncado ou ambíguo, TC1, LSPCON, perda de propriedade, suspensão, tela em transição ou B ocupado impedem a operação.
2. **Leitura externa.** O [IntelFB](../kexts/XeGfxIntelFB/intelfb.cpp) conecta o [diagnóstico manual](../kexts/XeGfxIntelFB/xefb_hdmi_adlp.h) ao [leitor GMBUS](../kexts/XeGfxIntelFB/xefb_hdmi_edid.h). Quando acionado, ele envia comandos DDC. Cada tentativa verifica até oito blocos de EDID duas vezes, compara a base por último e descarta dados parciais. O histórico guarda apenas o resultado resumido. Não anuncia uma segunda tela, nem divulga o EDID ou o número de série.
3. **Cálculo de 1080p60.** O [planejador](../kexts/XeGfxIntelFB/xefb_hdmi_fhd.h) exige RGB de 8 bits, CTA 16 ou temporização explícita equivalente, 148,5 MHz e totais 2200 × 1125. Com os registros medidos e um EDID sintético, calculou uma superfície linear de 7.680 bytes por linha, 8.294.400 bytes no total. O cálculo de CDCLK coincidiu com o [leitor do WhateverXe](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/b63fc37f4eb38b862ca1247ed6f5e43a93af9ee8/WhateverXe/kern_display13_clock.hpp) em 620.545 entradas de teste no domínio ADL-P sem modulação, incluindo 179,2 MHz para a combinação registrada no Acer. Esse valor é o relógio interno de display.
4. **Banco de memória de B.** A primeira versão guardava a faixa global em um único valor e não reservava o cursor. A comparação com o [i915](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/skl_watermark.c#L548) e o [WhateverXe](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/b63fc37f4eb38b862ca1247ed6f5e43a93af9ee8/WhateverXe/kern_display13_dbuf.hpp#L80) revelou que cada registrador precisa do índice relativo ao seu banco. Um controle numérico reproduziu a divergência. O cálculo corrigido, com as seis latências medidas e SAGV, separou os blocos 2048–4059 para imagem e 4060–4095 para cursor. Os valores relativos de B foram `0x07db0000` e `0x07ff07dc`. As 2.098.176 faixas não vazias de MBUS1 coincidiram com o modelo do WhateverXe. Uma delas produz o código de entrada desativada e foi recusada. A comparação cobriu a codificação e a decodificação de cada faixa utilizável.
5. **Reversão em simulação.** O [teste separado](../harness/hdmi/test_adlp.cpp) exercita cada PLL livre e sete palavras de temporização. Verifica perda de sinal, perda da posse dos recursos, falha de leitura e reversão em cada fase. A transação de programação ficou fora da kext.

## Verificação no notebook

**86 tarefas distintas aprovadas, nenhuma falha final e 10 condicionais sem execução nesta rodada.** A regressão geral aprovou 83 de 96 e omitiu 13 condicionais. A execução isolada cobriu três dessas 13. Os dois manifestos finais passaram em `--verify`, com árvore limpa, sem alterações nas entradas, sem casos ignorados e sem omissão obrigatória.

| Frente | Resultado | Alcance |
| --- | --- | --- |
| HDMI | 11 programas, incluindo 4.321 verificações ADL-P, 2.757 de hotplug, 611 de rota, 239 de áudio e 120 de E-DDC. Mais 14 testes Python de inventário. | Modelos e entradas sintéticas. Contagens incluem verificações internas de cada programa. |
| Framebuffer | 155 de 155 cenários sem erro e 26 de 26 falhas induzidas detectadas. | O simulador executou a implementação do IntelFB. Os quatro novos defeitos inseridos cobriram placa errada, segmento incorreto, extensão antiga e perda de evento de presença. |
| AGDC, Accel e VBlank | 47, 19 e 38 verificações respectivamente, cada grupo em duas execuções. | Contratos de host para cor, cópia, associação do painel e interrupções. |
| Builds | IntelFB, AGDC e Accel recompilados por dois caminhos com SDK 15.4. Os três pares tiveram UUID igual e coincidiram byte a byte com assinatura ad hoc equivalente. | Nenhuma nova importação de kernel frente à 04. Os 38 avisos existentes do Accel permaneceram idênticos. Os hashes de 11 arquivos instalados permaneceram iguais. |
| GPU isolada | Os 17 casos de leitura dos resultados da GPU passaram em duas rodadas. A verificação do tradutor confirmou 24 exportações e dois seletores de modo. | Plugin compilado com SDK 26.5, tradutor local, Mesa e kernel do sistema em uso. O teste não carregou o novo IntelFB. |

O UUID do IntelFB compilado é `DA1568F5-82CB-3CE7-8F21-61174E5B5E04`. O cliente GPU confirmou o plugin `6BFB5683-0A35-3BE5-8B21-88C4F585327E` e o tradutor `BF6F5E7B-AD33-34F4-88D3-4D9F7DD7CF61`. O Mesa da GPU `8086:46a3` informou Vulkan `1.4.363`. Na sondagem, mesh, task e geração de comandos DGC não apareceram disponíveis. As sessões 08 e 09 deverão conferir os recursos do backend efetivo antes de expor essas funções.

Ficaram de fora `gc6_guard` por sua exclusão com tela ativa, `llvm_alone`, `rust_translator`, `rust_wrapper`, `gpu_archive`, `gpu_events`, `gpu_residency`, `gpu_video`, `gpu_video_hdr` e `lowlat`. Esses dez itens não contam como aprovados.

### Comparação de imagens

Na primeira rodada isolada, 14 dos 20 PNGs sintéticos coincidiram byte a byte com a sessão 03. Os seis diferentes eram pares de entrada e saída do primeiro quadro de `alias`, `view` e `replace`. A comparação dos pixels decodificados encontrou desvio máximo de um nível em 255 por canal, já na entrada do filtro. Para cada entrada idêntica, a saída também foi idêntica. O [teste das camadas](../aci/tests/vfe/camadas.m) calcula a referência de CPU a partir da entrada efetivamente produzida e admite até um nível de diferença.

Na repetição, os 20 PNGs coincidiram byte a byte com a sessão 03. O plugin teve o mesmo hash nas três execuções. A origem da variação pontual do primeiro quadro permanece em aberto. A sessão 11 deverá comparar quadros iniciais e estabilizados em separado. Esse ensaio não demonstra ganho visual no painel.

### Cadência do painel interno

Três séries de 240 intervalos de `CADisplayLink`, após 15 chamadas de aquecimento por série. O painel permaneceu em 1920 × 1080. A API do modo informou 0 Hz, por isso o relatório apresenta os intervalos medidos. Os números em milissegundos medem as chamadas do aplicativo no sistema instalado. Não medem o sinal elétrico de VBlank nem o HDMI, e não houve comparação de desempenho entre versões.

| Série | Mediana | P95 | P99 | Máximo | Acima de 25 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 16,665 | 16,808 | 16,845 | 16,937 | 0 |
| 2 | 16,665 | 16,813 | 16,921 | 16,946 | 0 |
| 3 | 16,659 | 16,813 | 16,872 | 16,913 | 0 |

### Como reproduzir

O [guia de testes](../tools/tests/README.md) descreve dependências e limites. O [guia HDMI](../harness/hdmi/README.md) detalha a opção manual. A sequência abaixo roda os modelos sem consultar o HDMI físico. Utilizar uma pasta inédita.

```bash
out="$(mktemp -d)/hdmi"
python3 -IB tools/test.py --output "$out" --only 'xifb_hdmi*' --require xifb_hdmi \
  --require xifb_hdmi_probe --require xifb_sim --require k5_scaled \
  --require xifb_vblank --require runner_contract
python3 -IB tools/test.py --verify "$out"
```

O primeiro ensaio de integração revelou que o simulador não registrava a política de energia. A rodada seguinte expôs a falta de uma segunda configuração MBUS e de quatro leituras de estado durante o repouso simulado. A suíte passou a exercitar o registro de energia e essas leituras. Outros controles reproduziram falsos positivos com HPD dirigido, porta ainda em transição, mapeamento curto e índices globais de DBUF. Todos foram repetidos após as correções.

## Continuação

A sessão 05 começa com medições de repouso antes de compilar. Registrar a presença do HDMI mesmo quando o monitor estiver fora do inventário. Na sessão 12, ligar a alocação dinâmica à saída B, revisar PHY, alimentação, interrupções, publicação e reversão. Confirmar primeiro o caminho de 1080p60, depois os limites de 4K30 e 4K60, SCDC, ELD, DIP, HDA e PCM. O leitor interrompe a tentativa em caso de erro. A recuperação de um GMBUS que permaneça ativo mesmo após STOP ainda requer validação. A sessão 13 exige autorização específica para instalar, observar o EDID real, medir o sinal no monitor e testar som, reconexão e retorno após repouso. A meta de 3 W continua sem medição nesta sessão.

## Evolução do pedido inicial

A estimativa permanece em **50% do escopo total** e **42,86% dos sete pilares**. O cálculo mantém os nove blocos com peso igual e passos de 25 pontos. O avanço dentro de display ainda depende de imagem e áudio reais para o próximo patamar. A porcentagem é uma estimativa de escopo, sem equivalência com prontidão para uso diário.

| Bloco | Estimativa | Pendente principal |
| --- | ---: | --- |
| Resgate visual | 75% | Boot do candidato |
| Estudo do WhateverXe | 75% | Integração e revisão restante do acervo |
| 1 · IOSurface | 50% | CCS e sincronização até o consumidor |
| 2 · Display | 50% | Saída externa real, áudio, cor, FBC e PSR |
| 3 · Energia | 25% | Residência e consumo em repouso |
| 4 · Metal e AIR | 50% | ICB, instruções, memória e aplicativos |
| 5 · Shim XNU | 25% | Concorrência e pressão de memória |
| 6 · Mídia | 50% | Consumidor e ensaio HDR prolongado |
| 7 · Arquitetura e testes | 50% | Portabilidade e integração contínua |
