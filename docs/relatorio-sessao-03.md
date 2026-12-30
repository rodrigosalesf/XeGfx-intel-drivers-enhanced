# XeGfx Enhanced · relatório da sessão 03

**30/12/2026 · Saídas de vídeo, HiDPI e VBlank.** No Acer, os testes reproduziram três problemas da versão anterior. A consulta de cor podia usar outra saída, uma conexão indevida recebia o EDID do painel interno e a entrada de um segundo cliente podia apagar um VBlank pendente. As correções passaram nos testes automatizados. O notebook continuou usando o driver anterior. Os hashes dos 11 arquivos instalados conferidos permaneceram iguais.

A sessão começou em [2893b4e](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/2893b4e8eb3e60b9b39b63cdc8c837cf624f5069). A revisão de código testada foi [3d58840](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/3d58840f7cc8c39945f70289111190aabeea8e6b). O [roteiro](../continuar.md) define a sequência até a validação física.

## O que mudou

| Mudança | Falha reproduzida | Controle após a correção |
| --- | --- | --- |
| [Identificação por GPU e framebuffer](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/817a9be) | A ordem de enumeração alterava a cor e uma leitura podia usar uma referência substituída. O primeiro teste falhou em 14 de 32 verificações. | 47 de 47 verificações de AGDC, incluindo remoção, mapas trocados durante a leitura, índices ambíguos, GPU alheia, quatro leitores, 6.000 rodadas e 500 publicações. |
| [EDID e controles do painel](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/a81f38e) | O modelo registrou dez falhas ao consultar outra conexão ou um serviço já removido. | Dados e brilho do painel ficam na conexão local zero. O tamanho e o tipo do bloco são validados antes de acessar o cache. O modelo cobre extensão, leitura curta, dados inválidos e recusa sem modificar a saída. |
| [VBlank](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/943d805) | Oito falhas em 27 verificações. Reativar a interrupção podia reconhecer o sinal antes da entrega. A remoção liberava o registro durante uma chamada. | 38 de 38 verificações com a ponte de interrupções do i915 em registradores simulados. A máscara muda com o primeiro e o último cliente. A remoção por outra thread espera o fim da chamada. O teste inclui autorremoção e 4.096 ciclos de registro. |
| [HiDPI no Display 13](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/3d58840) | Faltava confrontar as propriedades fornecidas ao AGDC em cada mudança de modo. | O simulador verifica a área de trabalho em `XeFBSource` e o sinal nativo em `NVRMTiming`, inclusive na volta ao modo nativo. Verifica ainda o relógio, DDB, WM0 e SAGV do plano e do cursor. |

### Por que separar os identificadores

O índice do framebuffer vale dentro da GPU. A conexão DDC identifica a origem do EDID dentro daquele framebuffer. O pipe físico determina os registradores de cor. A seleção do AGDC usa agora o dispositivo PCI associado ao carregador, verifica o fabricante e a ascendência e mantém cada serviço retido durante a consulta. A publicação do mapa é protegida por uma trava curta. Leituras de propriedades e liberações ficam fora da trava.

O Acer observado não fornece `IOFBDependentIndex` no painel. O código admite zero implícito quando não há conflito e preserva uma saída explicitamente indexada como 1. Índices duplicados ou lacunas interrompem a sequência publicada. Uma remoção invalida a consulta mesmo dentro do intervalo de um segundo entre varreduras. Se não houver saída válida, o serviço antigo não volta como substituto. O limite do mapa continua em quatro entradas.

A máscara de cor automática vem de `XeFBPipeColour` da saída consultada. Mantivemos a compatibilidade da máscara positiva com o painel primário. Para as demais saídas ela apenas restringe o que cada uma anuncia. `xegfxagdc_fbcapex=0` continua desativando esses anúncios. Com a escala habilitada, 2560 × 1440 e 2880 × 1620 descrevem o buffer de trabalho do modelo. O sinal do painel continua em 1920 × 1080, com 2.250 × 1.132 tempos totais e relógio de 152,84 MHz.

**Limite de integração.** A rota Intel do [acelerador](../kexts/XeGfxAccel/accel/nvrm-accel.cpp#L590-L604) associa o painel à posição lógica 4. A [aplicação de cor](../kexts/XeGfxAccel/accel/nvrm-accel.cpp#L2665-L2670) ainda usa essa posição. O isolamento das respostas AGDC foi demonstrado com dois serviços simulados. Resta demonstrar o encaminhamento e a programação simultânea de dois monitores físicos. A ponte de VBlank ensaiada atende ao pipe A.

## Evidência no notebook

Bancada Acer Aspire 5 A515-57, Intel Alder Lake-H `8086:46A3`, macOS Tahoe 26.7.3 `25G342`. Painel interno CMN15F5 / N156HGA-EA3, eDP de 6 bpc. O sistema permaneceu com ACI-R1 em estágio 7, suspensão bloqueada e HDMI desconectado. Foram preservados a instalação, o estado da tela, a EFI e a NVRAM.

- **Host.** A linha de base passou em 15 testes direcionados. A rodada final passou em 81 trabalhos, sem falhas, casos ignorados ou omissões obrigatórias. A suíte de AGDC e a de VBlank passaram em duas configurações independentes, ASan com UBSan e TSan. Cada verificação é contada uma vez. A integridade dos resultados foi conferida com `--verify`.
- **Simulação.** Passaram os 118 cenários, ante 114 na base. Os testes detectaram as 21 falhas intencionais, ante 19. As duas novas falhas simulam o uso de EDID após remoção e o envio de dados para a conexão errada. O [guia de reprodução](../tools/tests/README.md#output-identity-and-vblank) contém os comandos.
- **Cor.** A seleção por EDID/VBT cobriu 16 entradas e profundidades de 6, 8 e 10 bpc. A política visual verificou 20.480 combinações aceitas entre 327.680 candidatas e 16 recusas. O teste de escrita de cor passou em 242 casos e 8.830 valores de entrada, sem acessar o hardware. O maior erro de coeficiente medido pelo teste foi 0,00771.
- **Compilação.** Os cinco trabalhos de compilação passaram. IntelFB e AGDC tiveram os plists e as assinaturas ad hoc validados. As quatro importações adicionais do IntelFB e as oito do AGDC constam das interfaces públicas declaradas de IOKit, Mach ou Libkern na revisão XNU consultada. Após a mesma assinatura, os executáveis das duas compilações locais coincidiram byte a byte. O Accel manteve as 38 advertências da rodada anterior, com as mesmas mensagens.
- **GPU isolada.** Os três trabalhos selecionados passaram. O cliente visual validou 17 casos de leitura, incluindo vistas IOSurface, camadas e transparência em BGRA, RGBA e sRGB. A GPU reportou Vulkan 1.4.363. A verificação da ABI confirmou 24 símbolos e dois controles de modo do tradutor. O plugin carregado pelo cliente tinha UUID `6BFB5683-0A35-3BE5-8B21-88C4F585327E` e o tradutor `BF6F5E7B-AD33-34F4-88D3-4D9F7DD7CF61`. O cliente usou o Mesa e o kernel já instalados. As novas extensões não participaram deste ensaio.
- **Cobertura.** A rodada de host omitiu 13 trabalhos condicionais. A execução separada cobriu três deles. Permaneceram de fora `gc6_guard` por usar a tela ativa, `llvm_alone` por falta da dependência exigida, os dois conjuntos Rust, arquivos Metal, eventos, residência, vídeo, HDR longo e baixa latência. Os testes de GPU desta sessão se limitaram ao caminho visual e à identificação das capacidades. Os [resultados anteriores](relatorio-sessao-02.md) têm suas próprias revisões e limites.

| Artefato local | UUID x86_64 | SHA-256 do executável assinado localmente |
| --- | --- | --- |
| XeGfxIntelFB | `B8F65C71-7752-38E3-9308-0AE248FCD1A4` | `cfd52cc6e16e02a133f68a1dde33060a454d5f82a050c92c00ecc753957496c8` |
| XeGfxAGDC | `BAA5F5B9-A31E-379D-958B-F38A515B242B` | `664bad0d8133180f0ccb9c972b841fa2908e2aeadf431bc706b58a99a36412dc` |

### Cadência com o driver já instalado

Em leitura do sistema ativo, `PIPE_MISC=0x01800150` indicava dithering no painel de 6 bpc. O AGDC anterior registrava uma saída sem índice, mapa vazio e máximo de um framebuffer. K5 e escala estavam habilitados. A máscara de cor estava em zero e não havia aplicação de gamma ou CSC registrada. Esses dados justificam o teste com índice implícito e limitam as conclusões sobre Night Shift.

Depois da compilação, uma sonda local usou o [display link do NSScreen](https://developer.apple.com/documentation/appkit/nsscreen/displaylink%28target%3Aselector%3A%29) da tela interna. Foram três janelas de 240 intervalos após 15 chamadas de aquecimento cada. A medição usou o relógio monotônico na entrada da chamada. Os percentis foram calculados pelo posto arredondado para cima, sem filtrar extremos.

| Janela | Mediana | P95 | P99 | Máximo | Acima de 25 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 16,661 ms | 16,816 ms | 16,907 ms | 17,083 ms | 0 |
| 2 | 16,654 ms | 16,895 ms | 17,144 ms | 26,016 ms | 1 |
| 3 | 16,654 ms | 16,913 ms | 17,134 ms | 27,715 ms | 1 |

A diferença mediana entre os [tempos previstos pelo sistema](https://developer.apple.com/documentation/quartzcore/cadisplaylink/targettimestamp) ficou em 16,6645 ms. A consulta de taxa nominal retornou zero. Dois dos 720 intervalos entre chamadas excederam 25 ms. Essa observação inclui o agendamento do processo. Medir o sinal elétrico, contar interrupções reais do candidato e atribuir ganhos de fluidez exigem outra comparação.

### Controle adicional de energia

No modelo Acer, forçar a perda de energia com `+modesleep=3` e sem as opções de recuperação produziu 198 falhas em cascata. A mesma execução na revisão inicial gerou um log idêntico byte a byte. Com a máscara `xeintelfbpower=0x38000` usada pelo simulador para restaurar o hardware, o caso terminou com 1.004 quadros, oito treinamentos e zero falhas. Nenhuma dessas opções foi aplicada ao boot. A condição sem recuperação permanece registrada para a sessão 07. A validação física de suspensão pertence à sessão 13.

## Progresso em relação ao pedido original

**47% do escopo total e 43% dos sete pilares.** Mantive os critérios da sessão 02. Cada bloco tem o mesmo peso, com 0 quando não há entrega, 25 para implementação parcial, 50 para uma parte relevante testada, 75 para a maior parte integrada com qualificação pendente e 100 para conclusão verificada. O total é 425/900 e os pilares somam 300/700. As correções ampliam a parte testada do pilar 2. Para chegar ao próximo patamar faltam a integração das saídas externas, a política de economia de tela e o preparo da comparação no equipamento.

| Bloco | Estimativa | Principal pendência |
| --- | ---: | --- |
| Recuperação visual | 75% | Verificar a integração no boot. |
| Estudo do WhateverXe | 50% | HDMI, áudio e revisão do acervo E1–E6. |
| 1 · IOSurface | 50% | CCS, cache e sincronização até o consumidor. |
| 2 · Display | 50% | Hotplug, áudio, FBC, PSR e prova de cor e cadência no painel. |
| 3 · Energia | 25% | Firmware, suspensão completa e medição em repouso. |
| 4 · Metal e AIR | 50% | ICB, memória esparsa, instruções AIR e aplicativos. |
| 5 · Shim XNU | 25% | Concorrência prolongada e pressão física. |
| 6 · Mídia | 50% | Percurso até o consumidor e novo ensaio HDR longo. |
| 7 · Arquitetura e testes | 50% | Outras placas e gerações, integração contínua e isolamento de políticas. |

## Referências e limites

- A Apple trata o [índice ausente do framebuffer](https://github.com/apple-oss-distributions/IOGraphics/blob/76285384ff0ce63965a21b8023bf6d7e447fcc19/IOGraphicsFamily/IOFramebuffer.cpp#L8381-L8391) e o [registro de VBlank](https://github.com/apple-oss-distributions/IOGraphics/blob/76285384ff0ce63965a21b8023bf6d7e447fcc19/IOGraphicsFamily/IOFramebuffer.cpp#L8528-L8544) no IOGraphics. A revisão pública serve de referência de comportamento. O build Tahoe ativo pode divergir.
- As referências XNU para [parentesco no registro](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/iokit/IOKit/IORegistryEntry.h#L150-L155), [inatividade](https://developer.apple.com/documentation/kernel/ioservice/1810198-isinactive) e [espera com prazo](https://github.com/apple-oss-distributions/xnu/blob/ac9718fb1af618d5ce8678d0dc6e8a58f252216f/iokit/Kernel/IOLocks.cpp#L106-L109) orientaram o tratamento da vida útil dos serviços e das chamadas. As fontes Apple consultadas seguem a APSL e os avisos de cada arquivo.
- A comparação com i915 usou os arquivos sob MIT para [formato e dithering](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/intel_display.c#L3219-L3259), [tabelas de cor](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/intel_color.c#L1573-L1658) e [limiares SAGV](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/i915/display/skl_universal_plane.c#L828-L857).
- O [contrato de cor do WhateverXe-Enhanced](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/d0065a4eeb30aa97c4c4746b271c9255458bb317/WhateverXe/kern_display13_color.hpp) separa a identidade do pipe dos índices de framebuffer e DDI. Foi usado como referência, sob a [licença do repositório](https://github.com/rodrigosalesf/WhateverXe-Enhanced/blob/d0065a4eeb30aa97c4c4746b271c9255458bb317/LICENSE.txt). A implementação respeita as licenças dos [componentes XeGfx](../NOTICE).
