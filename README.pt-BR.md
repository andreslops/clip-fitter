[English](README.md) | **Português**

# Clip Fitter

Um pequeno aplicativo para Windows que cria cópias de clipes de vídeo cortadas no quadro exato e
que cabem dentro de um limite de tamanho (20 MB por padrão), mantendo a resolução e a taxa de
quadros originais. Feito para compartilhar clipes de jogos onde o envio tem tamanho limitado. O
vídeo é codificado em H.264 na GPU com o NVIDIA NVENC, ou na CPU com o x264 em PCs sem ele.

![Clip Fitter com um clipe de Rocket League aberto](docs/main-window.png)

## Recursos

- **Corte no quadro exato.** Prévias ao vivo do primeiro e do último quadro mantidos, que você pode
  avançar com as setas do teclado ou com os botões, arrastar na linha do tempo ou digitar como
  número do quadro ou tempo.
- **Cabe no limite de tamanho.** A taxa de bits é calculada a partir do limite e da duração da
  seleção; se ainda assim a cópia ficar grande demais, ela é codificada de novo até caber.
- **Controle de áudio.** Mantenha ou descarte cada faixa, ajuste o volume dela e um volume geral
  (até 300%) e misture as faixas mantidas em uma só (ativado por padrão).
- **Prévia do resultado real.** O player renderiza a cópia de verdade, então você vê a compressão e
  ouve as mudanças no áudio antes de salvar.
- **Menu do botão direito.** Abra um vídeo no Clip Fitter ou comprima-o na hora, sem abrir a janela.
- **Lembra o seu limite de tamanho** entre uma execução e outra.

![O player de prévia tocando a cópia renderizada](docs/preview-player.png)

## Requisitos

- Windows 10 ou 11, 64 bits
- Recomendado: uma GPU NVIDIA com driver atualizado. Sem ela, o vídeo é codificado na CPU, o que é
  mais lento (o painel OUTPUT mostra qual está em uso)
- [.NET 8](https://dotnet.microsoft.com/download/dotnet/8.0): o SDK para compilar, ou apenas o
  Desktop Runtime para executar uma cópia já compilada
- [ffmpeg](https://ffmpeg.org/download.html): `ffmpeg.exe` e `ffprobe.exe` no `PATH` ou em
  `C:\ffmpeg\bin`

A interface do aplicativo é em inglês.

## Compilação

Na pasta do repositório:

```powershell
dotnet publish ClipFitter -c Release -o app
```

Depois, execute `app\ClipFitter.exe`.

### Um único exe para compartilhar

Isto empacota o .NET e o ffmpeg (obtido de `C:\ffmpeg`) em um único exe grande, de modo que o outro
PC só precisa do Windows:

```powershell
.\build-portable.ps1
```

O script gera `dist\ClipFitter.exe` e um `dist\ClipFitter.zip` pronto para enviar. Se o ffmpeg
estiver em outro lugar, acrescente `-FfmpegFolder <pasta>`. Se o Windows disser que a execução de
scripts está desabilitada, use
`powershell -ExecutionPolicy Bypass -File .\build-portable.ps1`.

Compilações do ffmpeg feitas com `--enable-gpl` são software GPL: se você compartilhar o exe,
repasse a licença do ffmpeg e informe onde está o código-fonte dele.

## Como usar

1. Abra um vídeo, ou arraste um para a janela ou para o exe.
2. Defina o primeiro e o último quadro a manter.
3. Escolha as faixas de áudio e o limite de tamanho.
4. Clique em **Play preview** para conferir o resultado e depois em **Create copy**.

A cópia é salva ao lado do original como `nome (20MB).mp4`, a menos que você escolha outro nome.
Os tamanhos usam 1 MB = 1.000.000 bytes.

### Controles

| Onde | Entrada | Ação |
|---|---|---|
| Janela principal | Seta esquerda / direita | Move o quadro selecionado (START ou END) em um |
| Player de prévia | Espaço | Reproduzir / pausar |
| Player de prévia | Seta esquerda / direita | Voltar / avançar 10 segundos |
| Player de prévia | `,` / `.` | Voltar / avançar um quadro |
| Player de prévia | Roda do mouse | Aumentar / diminuir o volume em 5% |
| Player de prévia | F ou clique duplo | Tela cheia |
| Player de prévia | Esc | Sair da tela cheia ou fechar o player |

### Menu do botão direito

Clique em **Add to right-click menu** na barra de título para adicionar duas entradas para arquivos
`.mp4`, `.mkv` e `.mov`, apenas para o seu usuário:

- **Open with Clip Fitter**: abre o vídeo no aplicativo.
- **Compress with Clip Fitter**: grava uma cópia do vídeo inteiro ao lado do original usando o seu
  último limite de tamanho, com todas as faixas de áudio misturadas em uma. Nenhuma janela aparece,
  a não ser que algo falhe.

As entradas apontam para o local onde o exe estava quando você as adicionou; se movê-lo,
adicione-as de novo. Para removê-las, execute `.\context-menu.ps1 -Remove`.

## Desenvolvimento

[ClipFitter/README.md](ClipFitter/README.md) (em inglês) descreve a organização do código e o
autoteste embutido. `clip_fitter.pyw` é a versão original em Python, mantida como referência.
