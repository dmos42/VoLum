<!-- Corps de l'issue que le workflow `upstream-release-watch.yml` ouvre quand
     une publication de guitarlum/VoLum n'est pas encore fusionnée dans
     `volum/linux-port`. Le placeholder `@TAG@` est remplacé par le tag détecté. -->

## Publication upstream non fusionnée : `@TAG@`

`guitarlum/VoLum` a publié `@TAG@` et ce tag n'est pas un ancêtre de
`volum/linux-port` (vérifié par le compare de l'API — voir le workflow
`upstream-release-watch.yml`, qui est ce qui a ouvert cette issue). Tant que la
fusion n'est pas passée en CI, la promesse « same amp as » des notes de version
Linux n'est plus garantie.

## Procédure (issue #22)

1. `git fetch upstream --tags`, puis fusionner le tag dans `volum/linux-port` :
   `git merge @TAG@`. Les changements du fork vivent dans
   `NeuralAmpModeler/linux/`, `packaging/`, `test/` et le fork iPlug 2 —
   upstream ne touche pas à ces chemins, la fusion doit passer sans conflit.
   Un conflit veut dire que le fork a fini par toucher au code audio : s'arrêter
   et relire avant d'aller plus loin.
2. Pousser et laisser le CI trancher : la vérification d'égalité d'octets des
   wrappers (`volum-wrapper-check`) et la comparaison WAV sont les gardiens — si
   la fusion a changé le son, ils échouent.
3. Quand c'est vert, couper un tag `v<version>-linux.*` (le numéro upstream
   reprend celui du tag fusionné), publier, et écrire dans les notes de version
   la ligne « same amp as `@TAG@` ».
4. Fermer cette issue en citant le tag dans le message de clôture.

La condition de convergence de #5 reste la sienne : si upstream livre Linux
lui-même, contribuer les morceaux de ce port en amont au lieu de maintenir deux
ports.
