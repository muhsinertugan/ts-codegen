# ===========================================================================
# Phase F — typed-native for iOS (CocoaPods). In ios/Podfile:
#
#   require Pod::Executable.execute_command('node', ['-p',
#     'require.resolve("typed-native/tools/rn/typed_native.rb", {paths: [process.argv[1]]})',
#     __dir__]).strip
#   typed_native_generate!(File.join(__dir__, '..'))   # before use_react_native!
#   ...
#   post_install do |installer|
#     react_native_post_install(...)
#     typed_native_configure!(File.join(__dir__, '..'), '<App target>')
#   end
#
# generate! runs generate.js so React Native's codegen (run by pod install)
# sees the loose specs. configure! adds the app's C++ TurboModules
# (native/modules) and the generated module providers to the app target, puts
# the generated headers on the header search path, and adds a build phase that
# regenerates on every build (a changed model needs no pod install; a new or
# changed TurboModule spec does, as with any RN spec).
# ===========================================================================
require 'json'

TYPED_NATIVE_TOOLS = __dir__

def typed_native_generate!(app_root)
  ok = system('node', File.join(TYPED_NATIVE_TOOLS, 'generate.js'), File.expand_path(app_root))
  raise 'typed-native: code generation failed' unless ok
end

def typed_native_configure!(app_root, target_name)
  require 'xcodeproj'
  app_root = File.expand_path(app_root)
  ios_dir = File.join(app_root, 'ios')
  project_path = Dir[File.join(ios_dir, '*.xcodeproj')].first
  project = Xcodeproj::Project.open(project_path)
  target = project.targets.find { |t| t.name == target_name } or raise "typed-native: no target #{target_name}"

  # sources: the app's modules + the generated providers, referenced relative to ios/
  config = (JSON.parse(File.read(File.join(app_root, 'package.json')))['typedNative'] || {})
  swift_out = (config['swift'] || {})['out'] || 'native/generated/swift'
  wanted = Dir[File.join(app_root, 'native/modules/*.{cpp,mm,h,swift}')] +
           Dir[File.join(app_root, 'native/generated/modules/*Provider.mm')]
  wanted += Dir[File.join(app_root, swift_out, '*.swift')] if config['swift']
  wanted = wanted.map { |p| Pathname.new(p).relative_path_from(Pathname.new(ios_dir)).to_s }.sort
  group = project.main_group['TypedNative'] || project.main_group.new_group('TypedNative')
  group.files.each do |ref|
    next if wanted.include?(ref.path)
    target.source_build_phase.remove_file_reference(ref)
    ref.remove_from_project
  end
  wanted.each do |path|
    next if group.files.any? { |f| f.path == path }
    ref = group.new_reference(path, :group)
    ref.source_tree = 'SOURCE_ROOT'
    target.source_build_phase.add_file_reference(ref) unless path.end_with?('.h')
  end

  search_paths = %w[
    $(SRCROOT)/../native/modules
    $(SRCROOT)/../native/generated
    $(SRCROOT)/../native/generated/models
    $(SRCROOT)/../native/generated/modules
    $(SRCROOT)/../native/third_party
  ]
  target.build_configurations.each do |config|
    paths = Array(config.build_settings['HEADER_SEARCH_PATHS'] || ['$(inherited)'])
    config.build_settings['HEADER_SEARCH_PATHS'] = (paths + search_paths).uniq
  end

  phase_name = '[TypedNative] Generate models and specs'
  phase = target.shell_script_build_phases.find { |p| p.name == phase_name } ||
          target.new_shell_script_build_phase(phase_name)
  # The project file is committed, so the script holds no machine-specific
  # path: node finds the installed typed-native package; failing that, the
  # tools are found relative to ios/ (where they were when pod install ran).
  fallback = Pathname.new(File.join(TYPED_NATIVE_TOOLS, 'generate.js')).relative_path_from(Pathname.new(ios_dir)).to_s
  phase.shell_script = <<~SH
    set -e
    if [[ -f "$PODS_ROOT/../.xcode.env" ]]; then source "$PODS_ROOT/../.xcode.env"; fi
    if [[ -f "$PODS_ROOT/../.xcode.env.local" ]]; then source "$PODS_ROOT/../.xcode.env.local"; fi
    export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
    NODE="${NODE_BINARY:-node}"
    GENERATE="$("$NODE" -p "try { require.resolve('typed-native/tools/rn/generate.js', {paths: [process.argv[1]]}) } catch (e) { '' }" "$SRCROOT/..")"
    if [[ -z "$GENERATE" ]]; then GENERATE="$SRCROOT/#{fallback}"; fi
    "$NODE" "$GENERATE" "$SRCROOT/.."
  SH
  phase.always_out_of_date = '1'
  target.build_phases.delete(phase)
  target.build_phases.insert(target.build_phases.index(target.source_build_phase), phase)
  project.save
end
