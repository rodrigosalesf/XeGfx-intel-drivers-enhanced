# Sessão 09A · Chrome, WebKit e mapeamento esparso

**O teste do Chrome passou em três processos novos na revisão [80886b4](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/80886b4c3c1b0ef700c4667405a1bc1d62fd7270).** A bancada usou o macOS 26.7.3 (25G342), Intel 8086:46a3 e o painel interno em 1920 × 1080. Os clientes Web rodaram na instalação de usuário [06C](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/482ee7b5e3693fe82923cacfc8b50c363f046956). O plugin experimental rodou à parte.

## O erro

O Chrome podia devolver todos os pixels corretos e terminar com código 2. O log mostrava expiração do prazo de encerramento e erros de superfície. Alterar apenas o comprimento do caminho temporário não resolveu. A pasta pessoal fictícia usada pelo primeiro executor também coincidiu com uma solicitação do Chaves no macOS.

O [lançador](../tools/tests/gpu/web_scene.py) conserva a pasta pessoal definida pelo sistema e pede um perfil novo, com o Chaves de teste do Chromium. A assinatura do aplicativo é verificada. O teste mantém a aceleração e o sandbox. Nunca redefina as chaves do macOS para executar esse teste.

O código de saída passou a ser zero, mas uma repetição ainda acusou três mailboxes inválidas. O executor rejeitou essa tentativa. Agora ele pede ao Chrome o DOM e a imagem final da [página sintética](../tools/tests/gpu/probe.html). Um [segundo programa](../tools/tests/gpu/web_surface.c) valida essa imagem e sua orientação. Erros de encerramento, de composição ou de leitura impedem a aprovação.

## Resultados

| Seleção | Revisão | Observação |
| --- | --- | --- |
| 97 trabalhos locais | [9b9458e](https://github.com/rodrigosalesf/XeGfx-intel-drivers-enhanced/commit/9b9458e655c06e1ffa653fb2538b5c43609263bd) | Manifesto da sessão anterior reconferido com exigência de mesma revisão. |
| 18 trabalhos de integração | 9b9458e | A rodada interrompida foi refeita do início. Plugin isolado, AIR, ABI, sincronização, Core Image, cache, texturas, AVPlayer e codecs. |
| Quatro trabalhos Web e painel | 80886b4 | Controles de CPU, WKWebView, Chrome 159.0.8154.113 e relógio do painel. Duas repetições adicionais do Chrome. |
| 31 trabalhos de CI local | 80886b4 | Incluem as verificações em CPU do cliente Web. O simulador cobriu 169 cenários e detectou 30 falhas injetadas. |

As seleções se sobrepõem. Todos os trabalhos exigidos em cada seleção passaram. Os três perfis independentes do Chrome produziram a mesma imagem final. Cada processo verificou 589.824 pixels em WebGL 2, 589.824 na cópia para Canvas 2D e 9.216 na imagem composta. O resultado do Chrome foi Intel Xe via ANGLE Metal. WebKit informou Apple GPU, sem identificar o dispositivo exato.

O Chrome sem janela reportou CVDisplayLink −6670. O cliente separado do painel mediu 240 intervalos, com mediana de 16,671 ms e p95 de 17,6184 ms entre callbacks. O ensaio mede o relógio de apresentação do sistema. Os tempos de leitura síncrona de pixels não são uma medida de FPS.

O plugin esparso testou 317.524 bytes, incluindo bordas parciais, registros descartados, dependências de evento e orçamento insuficiente. O recurso permanece experimental e desligado por padrão. O [guia do executor](../tools/tests/README.md) explica os parâmetros e as condições para repetir o ensaio.

## Limites

O resultado vale para a cena repetível e para o ambiente descrito. A reprodução de uma sessão de uso normal de Safari ou Chrome, o WindowServer, HDMI com áudio, suspensão e outras gerações físicas continuam em aberto. Esta sessão não instalou candidatos.
