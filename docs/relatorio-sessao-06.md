# Sessão 06 · HDMI 1080p60 e sincronização de superfícies

**O código do transmissor chegou à branch. A saída física continua sem validação.** O Acer permaneceu com o par ACI-R1 anterior. A preparação da instalação parou antes da primeira troca de arquivo por uma leitura incompleta de um insumo do macOS. Não houve reinício ou alteração de EFI ou NVRAM.

| Referência | Revisão |
| --- | --- |
| Início da sessão | [279f72f](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/279f72f98672387381e2df689306ef05b638e65d) |
| Código das kexts e do plugin, regressões e GPU | [a20a937](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/a20a937cb0bc42c65c9c1677b091620b60351627) |
| Diagnóstico passivo e testes de inventário | [cdbec60](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/cdbec600383de9ecd01ed00260e914dbe067e98a) |
| Bancada | Intel Alder Lake-H `8086:46a3`, subsistema `1025:1616`, macOS 26.7.3 `25G342`, eDP 1920 × 1080 de 6 bpc |

A publicação pelo conector do GitHub gerou novos identificadores de commit. Os manifestos preservam as revisões locais. O código foi conferido pelo identificador da árvore Git.

| Manifesto local | Revisão pública | Árvore comum |
| --- | --- | --- |
| `62f7788` | `a20a937` | `c14db058125d25314a7b1d3d3b1a0dd3687b5288` |
| `7e6e026` | `cdbec60` | `7172ce3c0a06c6d60669ece476e4fe1c02c105f8` |

## Da leitura da porta ao envio de quadros

Na 04B, o IntelFB conseguia preparar um plano. Nesta sessão ele recebeu um caminho manual de transmissão pela DDI B. A primeira meta é ver oito barras de cor por cerca de dez segundos e conferir 1920 × 1080 a 60 Hz no próprio monitor. A segunda é acompanhar uma janela em movimento. A [sequência de testes](../harness/hdmi/README.md#manual-1080p60-transmitter) separa essas duas provas.

- O opt-in exige a placa conhecida e uma rota fixa da VBT no pino 2. A opção pode ficar em uma personalidade de laboratório assinada. Os plists distribuídos mantêm o padrão anterior. Inicialização, reconexão, leitura de estado e retomada não ligam o transmissor.
- Cada partida exige a tela interna ativa, recursos B disponíveis, dois percursos consistentes pelo EDID e um plano RGB de 148,5 MHz. O código verifica o nível da PHY, um PLL livre, o banco de buffers e o estado de energia. A sequência inclui timing, CSC, AVI, TMDS, plano e confirmação de avanço do contador.
- A reserva de 16 MiB usa `xgScanoutMap` do residente i915. O IntelFB alterna dois espaços de 8 MiB. O Accel entrega uma vista síncrona de uma superfície BGRA linear concluída. Há cópia por CPU. Cursor e sobreposições em planos independentes podem ficar fora da imagem.
- O monitoramento trata retirada do cabo, transição de energia, perda de propriedade, estagnação e ausência do primeiro quadro. A memória fica retida se o desligamento ou o mapeamento reverso falhar. Conferir `debug.xefb_hdmi_status` antes de outra tentativa.
- O inventário opcional `--mirror-status` confere os contadores antes e depois da amostra DDC. `--audio-path` restringe a lista de codecs aos filhos do controlador HDEF. Os testes rejeitam mudanças de sequência, contadores incompatíveis e topologias ambíguas. Identificadores de rota ficam fora do JSON.

As [referências técnicas e licenças](../licenses/XeGfx-HDMI-references.txt) registram o trabalho do WhateverXe-Enhanced, a referência de Display 13 e as verificações contra i915. O encerramento da [issue 14](https://github.com/rodgod-rr/XeGfx-intel-drivers/issues/14) diz respeito à tabela de 129 entradas. O HDMI do Alder Lake exige prova própria.

## O que o Acer mostrou

| Observação anterior à instalação | Limite da evidência |
| --- | --- |
| HPD B alto, detector ativo, relógio B desligado, DPLL1 no painel e DPLL0 desligado | Cabo detectado. A rota VBT e o EDID externo continuam pendentes. |
| Somente o eDP online, quadro interno em movimento | O driver anterior estava na memória. Não se observou sinal externo. |
| HDEF `8086:51c8`, SimpleHDA iniciado, endereço 0 com Realtek `10ec:0256` | Nenhum codec Intel de display enumerado nesse controlador. As saídas observadas foram integrada e Bluetooth. |
| `hda-gfx` textual coincidente | A associação física do pino, conversor, ELD, DIP e áudio estéreo segue aberta. |

Não houve prova de desktop estendido, reprodução HDMI, 4K, hotplug físico ou retomada do sistema. O candidato limita a transmissão a 1080p60. Os anúncios 4K e LPCM no EDID só orientam ensaios futuros.

## Sincronização e cobertura das demais frentes

O fechamento de outro cliente podia afetar quem aguardava uma superfície e contaminar a contagem de conclusão. O teste de duas filas também encontrou 3.024 pixels incorretos em cada uma das duas primeiras leituras, com quatro cópias ao todo. O Accel da branch passou a acordar os interessados no identificador correto. O plugin barra a publicação parcial cancelada e as conclusões tardias. A verificação corrigida comparou **9.072 pixels, duas cópias e zero divergências**, inclusive após reuso do identificador.

O cliente Metal isolado alternou duas filas com uma espera atrasada. A primeira versão do teste esgotou o prazo pois aguardava um envio síncrono antes de sinalizar. O envio em outra thread removeu essa dependência. O teste final verificou 24 conclusões, 737.280 pixels e 196.608 bytes de preenchimento sem divergência. O WindowServer continuou com o plugin instalado. Cancelamento e reuso foram exercitados no teste de CPU.

A consulta Vulkan do Acer relatou API 1.4.363, indexação, descriptor buffer, semáforos de linha do tempo e tesselação. Mesh, task e os caminhos de comandos gerados consultados não apareceram. Para ICB e AIR, validar cada recurso no dispositivo antes de habilitá-lo. Os testes de planos de vídeo e de sincronização do shim passaram. Permanecem abertas a resolução CCS, a pressão de memória real, as medições RC6, a validação de aplicativos e a sessão longa HDR.

## Verificação reproduzível

| Execução | Resultado |
| --- | --- |
| Regressão P0 na revisão de entrada | 12 aprovações |
| Candidato `62f7788` | 84 trabalhos aprovados e 14 omitidos no conjunto amplo. Nenhuma falha ou omissão de trabalho obrigatório. |
| Simulação dentro do conjunto amplo | 169 de 169 cenários, 30 defeitos injetados detectados. Quatro cobrem nível elétrico, CSC, limite de linha e buffer ainda em uso. |
| GPU isolada em `62f7788` | 5 de 5. Eventos Metal, superfície, recursos Vulkan, referência visual e ABI do tradutor. |
| Diagnóstico em `7e6e026` | 21 testes em Python 3.9 e 3.16. `xifb_hdmi_probe` aprovado e manifesto verificado. |

A rodada de GPU cobriu cinco das omissões da rodada ampla. As demais foram `gc6_guard`, `llvm_alone`, `lowlat`, `rust_translator`, `rust_wrapper`, `gpu_archive`, `gpu_residency`, `gpu_video` e `gpu_video_hdr`. O guard de GC6 foi excluído na máquina com a tela ativa. Os casos de Rust, LLVM e os ensaios de GPU adicionais precisam de ambiente ou execução próprios. Resultados de rodadas repetidas não foram somados como casos distintos.

Os três builds independentes de IntelFB, AGDC e Accel da branch coincidiram com as imagens do executor após a mesma assinatura ad hoc. O IntelFB de teste usa esse código. No Acer, o plugin atual depende de contadores e do ajuste do ACI-R1. Para preservar essa interface, o candidato **local** de Accel incorporou somente o emissor HDMI sobre a fonte ACI-R1 anterior. A correção de espera de superfícies do Accel da branch e o plugin novo ficam restritos aos testes. As duas versões de Accel têm identificações diferentes.

## Instalação interrompida

A imagem de Recuperação da mesma versão teve 140 blocos conferidos contra sua lista e 14 ferramentas verificadas. A restauração em cópia descartável recuperou as duas kexts e a coleção. Cinco falhas induzidas na troca voltaram ao estado anterior. O preparo administrativo fez outra cópia protegida, assinou o par e repetiu o ensaio. A leitura incompleta de uma referência da Apple impediu a criação da nova coleção antes da troca. Houve leituras curtas em utilitários do sistema. A causa permanece indeterminada.

Os hashes dos pacotes originais, da cópia da coleção auxiliar e dos 18 arquivos de controle continuaram iguais. O teste da Recuperação foi feito em arquivos e em diretório descartável. A inicialização física da Recuperação continua sem prova.

**Prioridade de retomada** — resolver e verificar a leitura do macOS antes de outra tentativa. Preservar o ACI-R1 e usar os registros privados do notebook. Descartar o procedimento de montagem adicional da imagem de sistema ativa. Deixar a instalação suspensa até ter referências completas, uma coleção candidata inspecionada fora do sistema ativo e recuperação revalidada.

## Progresso

A [escala da 04B](relatorio-sessao-04b.md#evolução-do-pedido-inicial) mantém nove blocos de peso igual em passos de 25 pontos. A estimativa segue em **50% do escopo total** e **42,86% dos sete pilares**. A integração avançou dentro dos dois primeiros pilares. A próxima mudança de faixa depende da prova até o consumidor, do sinal externo e do áudio. A estimativa não mede a chance de um boot bem-sucedido.
