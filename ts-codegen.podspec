# ts-codegen's iOS side, linked into the app by React Native's autolinking
# (react-native.config.js). Loading it installs the CocoaPods hook that adds
# the app's TurboModule files and the generate build phase to the app target
# (tools/rn/ts_codegen.rb), so the Podfile needs no ts-codegen lines.
require 'json'
require_relative 'tools/rn/ts_codegen'

package = JSON.parse(File.read(File.join(__dir__, 'package.json')))

TsCodegen.install_post_install_hook! if defined?(Pod::Installer)

Pod::Spec.new do |s|
  s.name         = 'ts-codegen'
  s.version      = package['version']
  s.summary      = package['description']
  s.homepage     = 'https://github.com/muhsinertugan/ts-codegen'
  s.license      = { :type => 'MIT', :file => 'LICENSE' }
  s.authors      = 'ts-codegen'
  s.source       = { :git => 'https://github.com/muhsinertugan/ts-codegen.git', :tag => s.version.to_s }
  s.platforms    = { :ios => '15.1' }
  # The pod itself has no code: the app's modules are compiled in the app target.
  s.source_files = 'tools/rn/ios/TsCodegen.m'
end
