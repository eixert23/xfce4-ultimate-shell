# Translations. Make sure the gettext binaries are on the distro images (CI, deb build).
i18n = import('i18n')
i18n.gettext(gettext_package,
  preset: 'glib',
  args: ['--from-code=UTF-8', '--add-comments=TRANSLATORS:']
)
