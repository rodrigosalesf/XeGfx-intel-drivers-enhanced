# Sessão 04 · HDMI 4K60 e áudio no Acer

**30 de dezembro de 2026 · [Roteiro](../continuar.md) · [Sessão 03](relatorio-sessao-03.md)**

A sessão avançou a negociação de vídeo e áudio e corrigiu a associação do painel interno no Accel. **O candidato ainda não ativa HDMI físico nem reproduz áudio.** No Acer A515-57 com Intel `8086:46A3` e macOS 26.7.3 `25G342`, o sistema em uso continuou no ACI-R1, estágio 7. A leitura passiva mostrou somente o painel interno de 1920 × 1080, uma saída integrada estéreo a 44,1 kHz e um codec HDA. Nenhum codec digital Intel apareceu na consulta. Não houve troca de modo, instalação, reinicialização ou alteração na EFI ou NVRAM.

O ponto de partida foi [24640e1](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/24640e1954aa2101e8c0910381b31b87d612abde). A revisão de código é [f00346c](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/f00346c81163363b75e09e3581614903bd8458cf). A comparação do pedido original usa a mesma escala das sessões anteriores.

## Evolução verificada no notebook

| Área | Defeito ou lacuna | Resultado |
| --- | --- | --- |
| Executor | Os seis programas HDMI não faziam parte da regressão. | Dez programas em `xifb_hdmi`, com compilação, execução, sanitizadores e confirmação individual. O teste do executor detecta programas omitidos ou vazios. |
| Accel e AGDC | Uma saída secundária podia assumir a posição do painel. A reprodução inicial falhou em 11 de 16 verificações. Um controle adicional mostrou que um índice ausente era ambíguo. | O Accel exige a GPU correta e um painel reconhecido quando falta o índice. Mantém a posição lógica 4 do painel. Passaram 19 verificações do Accel e 47 do AGDC com dois conjuntos de sanitizadores. Continua pendente uma segunda saída com caminho próprio de cor e cópia. |
| IntelFB | O firmware podia descrever uma rota ambígua. | A opção `xeintelfbhdmiinfo=1`, desligada por padrão, usa o VBT já lido pelo painel no Display 13 e publica apenas uma rota fixa válida. O simulador passou em 130 cenários e detectou 22 falhas induzidas, inclusive um limite HDMI incorreto. |
| EDID e hotplug | O monitor novo podia herdar dados do anterior. Oito de 12 verificações iniciais falharam. Uma leitura curta podia reutilizar o checksum antigo. | O modelo valida blocos completos, relê a base e descarta respostas antigas em desconexão, troca de modo e suspensão. Foram 2.757 verificações de hotplug e sinal, incluindo mil conexões alternadas, e 120 de E-DDC. |
| Áudio | A confirmação de outra saída podia liberar áudio. Dados incompletos de LPCM e ELD podiam sobreviver a uma troca. | 611 verificações de rota HDA e 239 de áudio. O modelo exige o mesmo conector, geração e saída. Confere seleção do conversor, LPCM estéreo 48 kHz/16 bits, ELD, DIP, releitura e reversão. |
| Diagnóstico | Firmware, sinal, codec e saída do CoreAudio podem aparecer em etapas diferentes. | O [inventário passivo](../tools/hdmi_probe.py) mantém as observações separadas. Seis testes cobrem filtragem, falha parcial e dados ausentes. |

As contagens internas não devem ser somadas às tarefas do executor. O primeiro ensaio do perfil 4K continha um comprimento incorreto na amostra sintética. O teste foi corrigido e repetido. Uma execução intermediária interrompida sem manifesto foi descartada e repetida com sucesso.

## O que passou no modelo

- HDMI nativo fixo na DDI B, RGB de 8 bits, referência de 38,4 MHz. Para 3840 × 2160 a 60 Hz, o modelo exige VIC 97 ou temporização equivalente, orçamento de 594 MHz e SCDC nas duas pontas. Verifica PLL, pacote AVI, dimensões, totais, faixa de cor e sinal. Em falha, tenta restaurar os bits do receptor enquanto a conexão ainda pertence ao mesmo controlador.
- O modelo aceita 4K30 a 297 MHz quando anunciado e compatível. Um modo inferior também precisa estar anunciado. DP, USB-C, eDP, DVI, LSPCON, 10 bits e rotas incertas ficam fora do caminho HDMI. Uma declaração exclusiva de 4:2:0 impede a seleção RGB correspondente.
- Oito amostras públicas do [Linux KUnit](https://github.com/torvalds/linux/blob/7d0a66e4bb9081d75c82ec4957c50034cb0ea449/drivers/gpu/drm/tests/drm_kunit_edid.h) e o EDID real do painel interno passaram pelo seletor local. O perfil RGB de 340 MHz selecionou 4K30. O perfil de 200 MHz com 4K limitado a 4:2:0 selecionou 1080p. O painel interno e DVI foram recusados. O controle de 4K60 foi sintético.

## Aproveitamento do WhateverXe-Enhanced

O [acervo Acer](https://github.com/rodrigosalesf/WhateverXe-Enhanced/tree/b63fc37f4eb38b862ca1247ed6f5e43a93af9ee8) orientou o reconhecimento de DDI, o perfil LPCM e a reversão dos pacotes. A [etapa E5](https://github.com/rodrigosalesf/WhateverXe-Enhanced/tree/108465316dc8b511d7b0cf98cb2fcc6e6346d933) orientou a descoberta do conversor, os limites da propriedade do conector e a restauração seletiva. A [retomada ADL-P](https://github.com/rodrigosalesf/WhateverXe-Enhanced/commit/838fdef7ce4ce8ed82a026893532506ede6ac98b) motivou uma nova consulta após o retorno. Foram executados seis programas C++ e oito testes de eventos do acervo. O código não fixa o endereço do codec do Acer nem instala interceptações do AppleALC.

As [referências e licenças](../licenses/XeGfx-HDMI-references.txt) identificam as revisões do i915 e do WhateverXe. O [guia HDMI](../harness/hdmi/README.md) documenta a reprodução.

## Fechamento

A regressão de host terminou com **83 tarefas aprovadas, zero falhas e 13 condicionais omitidas**. As omissões foram o teste GC6 incompatível com a tela ativa, LLVM isolado, duas tarefas Rust e nove tarefas que dependem de GPU, tradutor ou mídia. O manifesto passou em `--verify`. IntelFB, AGDC e Accel foram compilados duas vezes. Os três pares têm UUID igual e coincidem byte a byte após assinatura ad hoc idêntica nas cópias locais. Os 38 avisos preexistentes do Accel permaneceram iguais. O único novo símbolo importado, `IOService::isInactive()`, consta de `IOKit.exports`. Os 11 arquivos instalados mantiveram os mesmos hashes.

O encerramento foi antecipado a pedido do usuário. Não houve nova rodada isolada de GPU nem nova medição de cadência. Antes da qualificação física faltam os adaptadores de DDC/SCDC, controle do sinal externo, associação ao serviço HDA, ativação do áudio e interrupção ordenada da transmissão. O teste físico deverá registrar o modo realmente transmitido, som, perda e recuperação de vídeo e áudio após repouso, antes de reconectar o cabo. Reprodução de vídeo 4K em um aplicativo não comprova sinal HDMI 4K60.

## Evolução estimada do pedido original

**50% do pedido completo**, frente a 47,22% na sessão 03. Os sete pilares mantêm **42,86%**. A estimativa usa nove blocos com pesos iguais e intervalos de 25 pontos. O estudo do WhateverXe avançou de 50% para 75% com a transferência dos contratos e a comparação com o acervo. O pilar de display permanece em 50% enquanto faltar integração física. A estimativa mede escopo de engenharia, sem equivalência com prontidão para produção.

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
